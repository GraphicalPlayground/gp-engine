// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "hotreload/ShaderHotReloadManager.hpp"
#include "IShaderIncludeResolver.hpp"
#include "ShaderCompilerManager.hpp"
#include "ShaderDependencyGraph.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <utility>

namespace gp::shaderc
{

void ShaderHotReloadManager::initialize(
    ShaderCompilerManager& compiler,
    ShaderDependencyGraph& dependencyGraph,
    const IShaderIncludeResolver* const includeResolver,
    IShaderFileWatcher* const fileWatcher,
    const ShaderHotReloadConfig& config
) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    m_compiler = &compiler;
    m_dependencyGraph = &dependencyGraph;
    m_includeResolver = includeResolver;
    m_fileWatcher = fileWatcher;
    m_config = config;
    m_trackedShaders.clear();
    m_pendingChanges.clear();
    m_knownFileHashes.clear();
    m_completedReloads.clear();
    m_reloadErrors.clear();
    m_nextHandleId = 1ULL;
    m_stats = ShaderHotReloadStats{};
}

ShaderHandleId ShaderHotReloadManager::registerTrackedShader(
    const ShaderCompileRequest& request, const ShaderCompileResult& initialResult, const gp::StringView shaderKey
) noexcept
{
    if (!request.isValid() || shaderKey.isEmpty() || (m_dependencyGraph == nullptr))
    {
        return kInvalidShaderHandleId;
    }

    gp::Vector<gp::String> depPaths{};
    depPaths.reserve(initialResult.dependencies.size() + 1u);
    for (const ShaderSourceDependency& dep: initialResult.dependencies)
    {
        depPaths.pushBack(dep.virtualPath);
    }
    if (depPaths.isEmpty() && !request.virtualPath.isEmpty())
    {
        depPaths.pushBack(request.virtualPath);
    }

    m_dependencyGraph->registerShaderDependencies(shaderKey, gp::ConstVectorView<gp::String>(depPaths));
    if (!request.virtualPath.isEmpty())
    {
        for (const gp::String& depPath: depPaths)
        {
            if (depPath != request.virtualPath)
            {
                m_dependencyGraph->registerIncludeEdge(request.virtualPath.view(), depPath.view());
            }
        }
    }

    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    const ShaderHandleId handleId = m_nextHandleId++;

    for (const ShaderSourceDependency& dep: initialResult.dependencies)
    {
        if (dep.contentHash.isValid())
        {
            updateKnownFileHashLocked(dep.virtualPath.view(), dep.contentHash);
        }
    }

    TrackedShader entry{};
    entry.handleId = handleId;
    entry.shaderKey = gp::String(shaderKey);
    entry.request = request;
    entry.lastKnownGood = initialResult;
    entry.generation = 1u;
    m_trackedShaders.pushBack(std::move(entry));
    return handleId;
}

bool ShaderHotReloadManager::unregisterTrackedShader(const ShaderHandleId handleId) noexcept
{
    gp::String removedKey{};
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        for (gp::USize i = 0u; i < m_trackedShaders.size(); ++i)
        {
            if (m_trackedShaders[i].handleId == handleId)
            {
                removedKey = std::move(m_trackedShaders[i].shaderKey);
                m_trackedShaders.removeAtSwap(i);
                break;
            }
        }
    }

    if (removedKey.isEmpty())
    {
        return false;
    }

    if (m_dependencyGraph != nullptr)
    {
        static_cast<void>(m_dependencyGraph->unregisterShader(removedKey.view()));
    }
    return true;
}

void ShaderHotReloadManager::notifyFileChanged(
    const gp::StringView virtualPath, const gp::UInt64 eventTimestampNs
) noexcept
{
    if (virtualPath.isEmpty())
    {
        return;
    }

    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    enqueueFileChangeLocked(virtualPath, eventTimestampNs);
}

gp::USize ShaderHotReloadManager::tick(const gp::UInt64 currentTimestampNs) noexcept
{
    if ((m_compiler == nullptr) || (m_dependencyGraph == nullptr))
    {
        return 0u;
    }

    // 1. Poll OS / mock file watcher for new filesystem events.
    if (m_fileWatcher != nullptr)
    {
        gp::Vector<ShaderFileEvent> polled{};
        m_fileWatcher->pollEvents(polled);
        if (!polled.isEmpty())
        {
            gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
            for (const ShaderFileEvent& ev: polled)
            {
                if (!ev.virtualPath.isEmpty())
                {
                    const gp::UInt64 ts = (ev.timestampNs > 0ULL) ? ev.timestampNs : currentTimestampNs;
                    enqueueFileChangeLocked(ev.virtualPath.view(), ts);
                }
            }
        }
    }

    // 2. Drain pending file changes whose debounce window has elapsed.
    gp::Vector<gp::String> maturedFiles{};
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        gp::USize i = 0u;
        while (i < m_pendingChanges.size())
        {
            const PendingFileChange& pending = m_pendingChanges[i];
            const bool matured = (currentTimestampNs >= pending.lastEventTimestampNs) &&
                                 ((currentTimestampNs - pending.lastEventTimestampNs) >= m_config.debounceWindowNs);
            if (matured)
            {
                maturedFiles.pushBack(std::move(m_pendingChanges[i].virtualPath));
                m_pendingChanges.removeAtSwap(i);
            }
            else
            {
                ++i;
            }
        }
    }

    if (maturedFiles.isEmpty())
    {
        return 0u;
    }

    // 3. Content-hash filter: skip files whose SHA-256 content did not actually change.
    gp::Vector<gp::String> trulyChangedFiles{};
    trulyChangedFiles.reserve(maturedFiles.size());
    for (const gp::String& filePath: maturedFiles)
    {
        if (m_config.enableContentHashFilter && (m_includeResolver != nullptr))
        {
            ShaderIncludeFile currentFile{};
            if (m_includeResolver->resolveInclude(filePath.view(), gp::StringView{}, currentFile) &&
                currentFile.contentHash.isValid())
            {
                gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
                if (isContentUnchangedLocked(filePath.view(), currentFile.contentHash))
                {
                    ++m_stats.unchangedHashSkips;
                    continue;
                }
                updateKnownFileHashLocked(filePath.view(), currentFile.contentHash);
            }
        }
        trulyChangedFiles.pushBack(filePath);
    }

    if (trulyChangedFiles.isEmpty())
    {
        return 0u;
    }

    // 4. Query bidirectional `#include` DAG for all transitively affected tracked shaders.
    gp::Vector<gp::String> affectedShaderKeys{};
    m_dependencyGraph->collectAffectedShaders(gp::ConstVectorView<gp::String>(trulyChangedFiles), affectedShaderKeys);
    if (affectedShaderKeys.isEmpty())
    {
        return 0u;
    }

    // 5. Gather compilation requests for every affected tracked shader.
    gp::Vector<ShaderHandleId> targetHandles{};
    gp::Vector<ShaderCompileRequest> batchRequests{};
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        for (const gp::String& affectedKey: affectedShaderKeys)
        {
            for (const TrackedShader& tracked: m_trackedShaders)
            {
                if (tracked.shaderKey == affectedKey)
                {
                    targetHandles.pushBack(tracked.handleId);
                    ShaderCompileRequest req = tracked.request;
                    req.flags = req.flags | ShaderCompileFlags::BypassCache;
                    batchRequests.pushBack(std::move(req));
                    break;
                }
            }
        }
    }

    if (batchRequests.isEmpty())
    {
        return 0u;
    }

    // 6. Recompile affected shaders in parallel via `ShaderCompilerManager::compileBatch()`.
    gp::Vector<ShaderCompileResult> batchResults{};
    static_cast<void>(m_compiler->compileBatch(gp::ConstVectorView<ShaderCompileRequest>(batchRequests), batchResults));

    // 7. Commit successful reloads (bumping generation) or emit errors preserving last-known-good shaders.
    for (gp::USize i = 0u; i < targetHandles.size(); ++i)
    {
        const ShaderHandleId handleId = targetHandles[i];
        ShaderCompileResult& res = batchResults[i];

        gp::String updatedShaderKey{};
        gp::Vector<gp::String> updatedDepPaths{};

        {
            gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
            ++m_stats.recompilesTriggered;

            TrackedShader* tracked = nullptr;
            for (TrackedShader& candidate: m_trackedShaders)
            {
                if (candidate.handleId == handleId)
                {
                    tracked = &candidate;
                    break;
                }
            }
            if (tracked == nullptr)
            {
                continue;
            }

            if (res.isValid())
            {
                ++tracked->generation;
                tracked->lastKnownGood = res;
                updatedShaderKey = tracked->shaderKey;

                for (const ShaderSourceDependency& dep: res.dependencies)
                {
                    updatedDepPaths.pushBack(dep.virtualPath);
                    if (dep.contentHash.isValid())
                    {
                        updateKnownFileHashLocked(dep.virtualPath.view(), dep.contentHash);
                    }
                }

                ShaderHotReloadEvent ev{};
                ev.handleId = handleId;
                ev.shaderKey = tracked->shaderKey;
                ev.generation = tracked->generation;
                ev.result = std::move(res);
                m_completedReloads.pushBack(std::move(ev));
                ++m_stats.reloadsSucceeded;
            }
            else
            {
                // Preserve last-known-good shader active; emit structured diagnostics only.
                ShaderHotReloadErrorEvent err{};
                err.handleId = handleId;
                err.shaderKey = tracked->shaderKey;
                err.preservedGeneration = tracked->generation;
                err.diagnostics = std::move(res.diagnostics);
                m_reloadErrors.pushBack(std::move(err));
                ++m_stats.reloadsFailed;
            }
        }

        if (!updatedShaderKey.isEmpty() && !updatedDepPaths.isEmpty())
        {
            m_dependencyGraph->registerShaderDependencies(
                updatedShaderKey.view(), gp::ConstVectorView<gp::String>(updatedDepPaths)
            );
        }
    }

    return targetHandles.size();
}

void ShaderHotReloadManager::pollReloadEvents(gp::Vector<ShaderHotReloadEvent>& outEvents) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    outEvents = std::move(m_completedReloads);
    m_completedReloads.clear();
}

void ShaderHotReloadManager::pollErrorEvents(gp::Vector<ShaderHotReloadErrorEvent>& outErrors) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    outErrors = std::move(m_reloadErrors);
    m_reloadErrors.clear();
}

gp::UInt32 ShaderHotReloadManager::getShaderGeneration(const ShaderHandleId handleId) const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    for (const TrackedShader& tracked: m_trackedShaders)
    {
        if (tracked.handleId == handleId)
        {
            return tracked.generation;
        }
    }
    return 0u;
}

bool ShaderHotReloadManager::getLastKnownGoodResult(
    const ShaderHandleId handleId, ShaderCompileResult& outResult
) const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    for (const TrackedShader& tracked: m_trackedShaders)
    {
        if (tracked.handleId == handleId)
        {
            outResult = tracked.lastKnownGood;
            return true;
        }
    }
    return false;
}

gp::USize ShaderHotReloadManager::getTrackedShaderCount() const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    return m_trackedShaders.size();
}

ShaderHotReloadStats ShaderHotReloadManager::getStats() const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    return m_stats;
}

void ShaderHotReloadManager::updateKnownFileHashLocked(
    const gp::StringView virtualPath, const gp::hashing::Hash256& hash
) noexcept
{
    for (FileHashRecord& record: m_knownFileHashes)
    {
        if (record.virtualPath.view() == virtualPath)
        {
            record.contentHash = hash;
            return;
        }
    }

    FileHashRecord record{};
    record.virtualPath = gp::String(virtualPath);
    record.contentHash = hash;
    m_knownFileHashes.pushBack(std::move(record));
}

bool ShaderHotReloadManager::isContentUnchangedLocked(
    const gp::StringView virtualPath, const gp::hashing::Hash256& newHash
) const noexcept
{
    for (const FileHashRecord& record: m_knownFileHashes)
    {
        if (record.virtualPath.view() == virtualPath)
        {
            return record.contentHash == newHash;
        }
    }
    return false;
}

void ShaderHotReloadManager::enqueueFileChangeLocked(
    const gp::StringView virtualPath, const gp::UInt64 eventTimestampNs
) noexcept
{
    ++m_stats.fileEventsReceived;
    for (PendingFileChange& pending: m_pendingChanges)
    {
        if (pending.virtualPath.view() == virtualPath)
        {
            pending.lastEventTimestampNs = eventTimestampNs;
            ++m_stats.debouncedEvents;
            return;
        }
    }

    PendingFileChange entry{};
    entry.virtualPath = gp::String(virtualPath);
    entry.lastEventTimestampNs = eventTimestampNs;
    m_pendingChanges.pushBack(std::move(entry));
}

}   // namespace gp::shaderc
