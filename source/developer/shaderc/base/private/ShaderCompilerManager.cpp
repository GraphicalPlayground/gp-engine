// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCompilerManager.hpp"
#include "IShaderFormat.hpp"
#include "IShaderIncludeResolver.hpp"
#include "platforms/base/system/Time.hpp"
#include "ShaderCache.hpp"
#include "ShaderDependencyGraph.hpp"
#include "ShaderFormatRegistry.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/sync/JobCounter.hpp"
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Builds a stable dependency-graph shader key from a compilation request.
/// @param[in] request Compilation request.
/// @return Logical key string (e.g., `"/Engine/Shaders/GBuffer.hlsl::mainPS"`).
[[nodiscard]] gp::String buildGraphShaderKey(const ShaderCompileRequest& request) noexcept
{
    gp::String key{};
    if (!request.debugName.isEmpty())
    {
        return request.debugName;
    }
    key.append(request.virtualPath.isEmpty() ? gp::StringView("inline.hlsl") : request.virtualPath.view());
    key.append(gp::StringView("::"));
    key.append(request.entryPoint.view());
    return key;
}

/// @brief Per-unique-job payload executed by `gp::thread::JobSystem` workers during `compileBatch()`.
struct BatchCompileJobPayload
{
    ShaderCompilerManager* manager{ nullptr };
    const ShaderCompileRequest* request{ nullptr };
    ShaderCompileResult* result{ nullptr };
};

/// @brief Stateless `JobEntryFunction` invoked on a `JobSystem` fiber worker.
/// @param[in] userData Pointer to `BatchCompileJobPayload`.
void executeBatchCompileJob(void* const userData) noexcept
{
    BatchCompileJobPayload* const payload = static_cast<BatchCompileJobPayload*>(userData);
    if ((payload != nullptr) && (payload->manager != nullptr) && (payload->request != nullptr) &&
        (payload->result != nullptr))
    {
        static_cast<void>(payload->manager->compileSync(*payload->request, *payload->result));
    }
}

}   // namespace

void ShaderCompilerManager::initialize(const ShaderCompilerManagerConfig& config) noexcept
{
    m_config = config;
    if (m_config.formatRegistry == nullptr)
    {
        m_config.formatRegistry = &ShaderFormatRegistry::get();
    }
}

bool ShaderCompilerManager::computeCacheKey(
    const ShaderCompileRequest& request, const gp::UInt32 formatVersion, ShaderCacheKey& outKey
) const noexcept
{
    outKey = ShaderCacheKey{};
    if (!request.isValid())
    {
        return false;
    }

    ShaderCacheKeyBuilder builder{};
    builder.appendUInt32(static_cast<gp::UInt32>(request.targetFormat));
    builder.appendUInt32(formatVersion);
    builder.appendUInt32(static_cast<gp::UInt32>(request.frequency));
    builder.appendUInt32(static_cast<gp::UInt32>(request.shaderModel));
    builder.appendUInt32(static_cast<gp::UInt32>(request.optimizationLevel));
    builder.appendUInt32(static_cast<gp::UInt32>(request.matrixPacking));

    // Exclude `BypassCache` from the key itself so bypassed compiles still overwrite the canonical DDC slot.
    const gp::UInt32 normalizedFlags =
        static_cast<gp::UInt32>(request.flags) & ~static_cast<gp::UInt32>(ShaderCompileFlags::BypassCache);
    builder.appendUInt32(normalizedFlags);

    builder.appendString(request.entryPoint.view());
    builder.appendString(request.virtualPath.view());
    builder.appendMacroSet(request.macros);

    if (!request.sourceOverride.isEmpty())
    {
        builder.appendString(request.sourceOverride.view());
    }
    else if (m_config.includeResolver != nullptr)
    {
        ShaderIncludeFile rootFile{};
        if (!m_config.includeResolver->resolveInclude(request.virtualPath.view(), gp::StringView{}, rootFile))
        {
            return false;
        }
        builder.appendHash256(rootFile.contentHash);
    }
    else
    {
        return false;
    }

    outKey = builder.finalize();
    return outKey.isValid();
}

bool ShaderCompilerManager::compileSync(const ShaderCompileRequest& request, ShaderCompileResult& outResult) noexcept
{
    outResult = ShaderCompileResult{};
    m_totalRequests.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);

    if (!request.isValid())
    {
        outResult.diagnostics.addError(gp::StringView("ShaderCompilerManager received an invalid request."));
        m_failedCompiles.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
        return false;
    }

    const ShaderFormatRegistry* const registry =
        (m_config.formatRegistry != nullptr) ? m_config.formatRegistry : &ShaderFormatRegistry::get();
    IShaderFormat* const format = registry->findFormat(request.targetFormat);
    if (format == nullptr)
    {
        outResult.diagnostics.addError(gp::StringView("No IShaderFormat backend registered for requested target."));
        m_failedCompiles.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
        return false;
    }

    ShaderCacheKey cacheKey{};
    const bool hasCacheKey = computeCacheKey(request, format->getFormatVersion(), cacheKey);
    const bool bypassCache = hasShaderCompileFlag(request.flags, ShaderCompileFlags::BypassCache);

    // Tier 1/2 Derived Data Cache lookup with transitive `#include` dependency content-hash validation.
    if ((m_config.shaderCache != nullptr) && hasCacheKey && !bypassCache)
    {
        const gp::UInt64 lookupStartNs = gp::platform::Time::nowNanoseconds();
        ShaderCacheEntry cached{};
        if (m_config.shaderCache->tryGet(cacheKey, cached))
        {
            bool dependenciesValid = true;
            if ((m_config.includeResolver != nullptr) && !cached.dependencies.isEmpty())
            {
                for (const ShaderSourceDependency& dep: cached.dependencies)
                {
                    if (dep.virtualPath.isEmpty() || !dep.contentHash.isValid())
                    {
                        continue;
                    }
                    ShaderIncludeFile liveFile{};
                    if (!m_config.includeResolver->resolveInclude(dep.virtualPath.view(), gp::StringView{}, liveFile) ||
                        (liveFile.contentHash != dep.contentHash))
                    {
                        dependenciesValid = false;
                        break;
                    }
                }
            }

            if (dependenciesValid)
            {
                outResult.succeeded = true;
                outResult.targetFormat = cached.targetFormat;
                outResult.frequency = cached.frequency;
                outResult.cacheKey = cacheKey;
                outResult.codeHash = cached.codeHash;
                outResult.bytecode = std::move(cached.bytecode);
                outResult.reflection = std::move(cached.reflection);
                outResult.dependencies = std::move(cached.dependencies);
                outResult.stats.wasCacheHit = true;
                outResult.stats.cacheLookupTimeNs = gp::platform::Time::nowNanoseconds() - lookupStartNs;
                outResult.stats.bytecodeSizeBytes = static_cast<gp::UInt64>(outResult.bytecode.size());

                recordDependencies(request, outResult);
                m_cacheHits.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
                m_succeededCompiles.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
                return true;
            }

            // A transitive `#include` changed on disk/overlay: evict stale entry and recompile.
            static_cast<void>(m_config.shaderCache->invalidate(cacheKey));
        }
    }

    m_cacheMisses.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);

    // Invoke backend format compiler.
    const bool ok = format->compile(request, m_config.includeResolver, outResult);
    outResult.cacheKey = cacheKey;

    if (!ok || !outResult.isValid())
    {
        m_failedCompiles.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
        return false;
    }

    // Store compiled artifact (including reflection) in DDC and update dependency graph.
    if ((m_config.shaderCache != nullptr) && hasCacheKey)
    {
        ShaderCacheEntry entry{};
        entry.targetFormat = outResult.targetFormat;
        entry.frequency = outResult.frequency;
        entry.codeHash = outResult.codeHash;
        entry.bytecode = outResult.bytecode;
        entry.reflection = outResult.reflection;
        entry.dependencies = outResult.dependencies;
        static_cast<void>(m_config.shaderCache->put(cacheKey, entry));
    }

    recordDependencies(request, outResult);
    m_succeededCompiles.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
    return true;
}

gp::USize ShaderCompilerManager::compileBatch(
    const gp::ConstVectorView<ShaderCompileRequest> requests, gp::Vector<ShaderCompileResult>& outResults
) noexcept
{
    outResults.clear();
    if (requests.isEmpty())
    {
        return 0u;
    }

    outResults.resize(requests.size());

    // Identify unique compilation keys to coalesce duplicate requests within the batch.
    const ShaderFormatRegistry* const registry =
        (m_config.formatRegistry != nullptr) ? m_config.formatRegistry : &ShaderFormatRegistry::get();

    gp::Vector<gp::USize> uniqueRequestIndices{};
    gp::Vector<ShaderCacheKey> uniqueKeys{};
    gp::Vector<gp::USize> requestToUniqueSlot{};
    requestToUniqueSlot.resize(requests.size(), 0u);

    for (gp::USize i = 0u; i < requests.size(); ++i)
    {
        const IShaderFormat* const format = registry->findFormat(requests[i].targetFormat);
        const gp::UInt32 version = (format != nullptr) ? format->getFormatVersion() : 0u;

        ShaderCacheKey key{};
        const bool keyValid = computeCacheKey(requests[i], version, key);

        gp::USize matchedUnique = static_cast<gp::USize>(-1);
        if (keyValid)
        {
            for (gp::USize u = 0u; u < uniqueKeys.size(); ++u)
            {
                if (uniqueKeys[u].isValid() && (uniqueKeys[u] == key))
                {
                    matchedUnique = u;
                    break;
                }
            }
        }

        if (matchedUnique != static_cast<gp::USize>(-1))
        {
            requestToUniqueSlot[i] = matchedUnique;
            m_batchDeduplicated.fetchAdd(1ULL, gp::MemoryOrder::Relaxed);
        }
        else
        {
            const gp::USize newSlot = uniqueRequestIndices.size();
            uniqueRequestIndices.pushBack(i);
            uniqueKeys.pushBack(key);
            requestToUniqueSlot[i] = newSlot;
        }
    }

    gp::Vector<ShaderCompileResult> uniqueResults{};
    uniqueResults.resize(uniqueRequestIndices.size());

    if ((m_config.jobSystem != nullptr) && (uniqueRequestIndices.size() > 1u))
    {
        gp::Vector<BatchCompileJobPayload> payloads{};
        payloads.resize(uniqueRequestIndices.size());

        gp::thread::JobCounter counter{};
        for (gp::USize u = 0u; u < uniqueRequestIndices.size(); ++u)
        {
            payloads[u].manager = this;
            payloads[u].request = &requests[uniqueRequestIndices[u]];
            payloads[u].result = &uniqueResults[u];

            const gp::thread::JobSystemResult dispatchResult = m_config.jobSystem->dispatch(
                &executeBatchCompileJob,
                &payloads[u],
                &counter,
                gp::thread::JobPriority::Normal,
                gp::thread::FiberStackTier::Large512KiB
            );
            if (dispatchResult != gp::thread::JobSystemResult::Success)
            {
                // Fallback inline if queue is saturated.
                static_cast<void>(compileSync(*payloads[u].request, *payloads[u].result));
            }
        }

        static_cast<void>(m_config.jobSystem->waitForCounter(counter, 0u));
    }
    else
    {
        for (gp::USize u = 0u; u < uniqueRequestIndices.size(); ++u)
        {
            static_cast<void>(compileSync(requests[uniqueRequestIndices[u]], uniqueResults[u]));
        }
    }

    gp::USize succeededCount = 0u;
    for (gp::USize i = 0u; i < requests.size(); ++i)
    {
        outResults[i] = uniqueResults[requestToUniqueSlot[i]];
        if (outResults[i].isValid())
        {
            ++succeededCount;
        }
    }
    return succeededCount;
}

ShaderCompilerManagerStats ShaderCompilerManager::getStats() const noexcept
{
    ShaderCompilerManagerStats stats{};
    stats.totalRequests = m_totalRequests.load(gp::MemoryOrder::Acquire);
    stats.cacheHits = m_cacheHits.load(gp::MemoryOrder::Acquire);
    stats.cacheMisses = m_cacheMisses.load(gp::MemoryOrder::Acquire);
    stats.batchDeduplicated = m_batchDeduplicated.load(gp::MemoryOrder::Acquire);
    stats.succeededCompiles = m_succeededCompiles.load(gp::MemoryOrder::Acquire);
    stats.failedCompiles = m_failedCompiles.load(gp::MemoryOrder::Acquire);
    return stats;
}

void ShaderCompilerManager::resetStats() noexcept
{
    m_totalRequests.store(0ULL, gp::MemoryOrder::Release);
    m_cacheHits.store(0ULL, gp::MemoryOrder::Release);
    m_cacheMisses.store(0ULL, gp::MemoryOrder::Release);
    m_batchDeduplicated.store(0ULL, gp::MemoryOrder::Release);
    m_succeededCompiles.store(0ULL, gp::MemoryOrder::Release);
    m_failedCompiles.store(0ULL, gp::MemoryOrder::Release);
}

void ShaderCompilerManager::recordDependencies(
    const ShaderCompileRequest& request, const ShaderCompileResult& result
) noexcept
{
    if ((m_config.dependencyGraph == nullptr) || result.dependencies.isEmpty())
    {
        return;
    }

    const gp::String shaderKey = buildGraphShaderKey(request);
    gp::Vector<gp::String> paths{};
    paths.reserve(result.dependencies.size());
    for (const ShaderSourceDependency& dep: result.dependencies)
    {
        paths.pushBack(dep.virtualPath);
    }

    m_config.dependencyGraph->registerShaderDependencies(shaderKey.view(), gp::ConstVectorView<gp::String>(paths));

    // Also register root-to-include edges so transitive reverse lookups work across multi-level headers.
    if (!request.virtualPath.isEmpty())
    {
        for (const ShaderSourceDependency& dep: result.dependencies)
        {
            if (dep.virtualPath != request.virtualPath)
            {
                m_config.dependencyGraph->registerIncludeEdge(request.virtualPath.view(), dep.virtualPath.view());
            }
        }
    }
}

}   // namespace gp::shaderc
