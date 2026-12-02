// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "hotreload/PollingShaderFileWatcher.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Time.hpp"
#include "threading/sync/UniqueLock.hpp"

namespace gp::shaderc
{

void PollingShaderFileWatcher::setPollIntervalNs(const gp::UInt64 pollIntervalNs) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    m_pollIntervalNs = pollIntervalNs;
}

gp::UInt64 PollingShaderFileWatcher::getPollIntervalNs() const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    return m_pollIntervalNs;
}

gp::USize PollingShaderFileWatcher::getWatchRootCount() const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    return m_watchRoots.size();
}

bool PollingShaderFileWatcher::addWatchRoot(
    const gp::StringView virtualMountPrefix, const gp::StringView physicalDirectory
) noexcept
{
    const gp::String normalizedPrefix = normalizeVirtualPrefix(virtualMountPrefix);
    const gp::String normalizedDir = normalizePhysicalDirectory(physicalDirectory);
    if (normalizedPrefix.isEmpty() || normalizedDir.isEmpty())
    {
        return false;
    }

    if (!gp::platform::FileSystem::isDirectory(normalizedDir))
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);

    for (gp::USize i = 0u; i < m_watchRoots.size(); ++i)
    {
        if (m_watchRoots[i].virtualMountPrefix == normalizedPrefix)
        {
            return false;
        }
    }

    WatchRoot root{};
    root.virtualMountPrefix = normalizedPrefix;
    root.physicalDirectory = normalizedDir;

    gp::Vector<ShaderFileEvent> ignoredEvents{};
    scanWatchRoot(root, 0ULL, false, ignoredEvents);

    m_watchRoots.pushBack(std::move(root));
    return true;
}

bool PollingShaderFileWatcher::removeWatchRoot(const gp::StringView virtualMountPrefix) noexcept
{
    const gp::String normalizedPrefix = normalizeVirtualPrefix(virtualMountPrefix);
    if (normalizedPrefix.isEmpty())
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);

    for (gp::USize i = 0u; i < m_watchRoots.size(); ++i)
    {
        if (m_watchRoots[i].virtualMountPrefix == normalizedPrefix)
        {
            m_watchRoots.removeAtSwap(i);
            return true;
        }
    }

    return false;
}

void PollingShaderFileWatcher::pollEvents(gp::Vector<ShaderFileEvent>& outEvents) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    if (m_watchRoots.isEmpty())
    {
        return;
    }

    const gp::UInt64 nowNs = gp::platform::Time::nowNanoseconds();
    if (m_pollIntervalNs > 0ULL && m_lastPollTimestampNs > 0ULL && nowNs >= m_lastPollTimestampNs &&
        (nowNs - m_lastPollTimestampNs) < m_pollIntervalNs)
    {
        return;
    }

    m_lastPollTimestampNs = nowNs;

    for (gp::USize i = 0u; i < m_watchRoots.size(); ++i)
    {
        scanWatchRoot(m_watchRoots[i], nowNs, true, outEvents);
    }
}

gp::String PollingShaderFileWatcher::normalizeVirtualPrefix(const gp::StringView rawPrefix) noexcept
{
    if (rawPrefix.isEmpty())
    {
        return gp::String{};
    }

    gp::String out{};
    out.reserve(rawPrefix.size() + 1u);
    if (rawPrefix[0u] != '/' && rawPrefix[0u] != '\\')
    {
        out.pushBack('/');
    }

    for (gp::USize i = 0u; i < rawPrefix.size(); ++i)
    {
        const char ch = (rawPrefix[i] == '\\') ? '/' : rawPrefix[i];
        if (ch == '/' && !out.isEmpty() && out[out.size() - 1u] == '/')
        {
            continue;
        }
        out.pushBack(ch);
    }

    while (out.size() > 1u && out[out.size() - 1u] == '/')
    {
        out.popBack();
    }

    return out;
}

gp::String PollingShaderFileWatcher::normalizePhysicalDirectory(const gp::StringView rawDir) noexcept
{
    if (rawDir.isEmpty())
    {
        return gp::String{};
    }

    gp::String out{};
    out.reserve(rawDir.size());

    for (gp::USize i = 0u; i < rawDir.size(); ++i)
    {
        const char ch = (rawDir[i] == '\\') ? '/' : rawDir[i];
        if (ch == '/' && !out.isEmpty() && out[out.size() - 1u] == '/')
        {
            continue;
        }
        out.pushBack(ch);
    }

    while (out.size() > 1u && out[out.size() - 1u] == '/')
    {
        out.popBack();
    }

    return out;
}

gp::String PollingShaderFileWatcher::mapPhysicalToVirtual(
    const WatchRoot& root, const gp::StringView physicalFilePath
) noexcept
{
    gp::String normalizedFile{};
    normalizedFile.reserve(physicalFilePath.size());
    for (gp::USize i = 0u; i < physicalFilePath.size(); ++i)
    {
        const char ch = (physicalFilePath[i] == '\\') ? '/' : physicalFilePath[i];
        if (ch == '/' && !normalizedFile.isEmpty() && normalizedFile[normalizedFile.size() - 1u] == '/')
        {
            continue;
        }
        normalizedFile.pushBack(ch);
    }

    gp::StringView relativeView(normalizedFile);
    const gp::USize rootLen = root.physicalDirectory.size();
    if (normalizedFile.size() > rootLen && normalizedFile.startsWith(root.physicalDirectory))
    {
        relativeView = gp::StringView(normalizedFile).substr(rootLen);
    }

    gp::String virtualPath = root.virtualMountPrefix;
    if (!relativeView.isEmpty() && relativeView[0u] != '/')
    {
        virtualPath.pushBack('/');
    }
    virtualPath.append(relativeView);
    return virtualPath;
}

void PollingShaderFileWatcher::scanWatchRoot(
    WatchRoot& root, const gp::UInt64 nowNs, const bool emitEvents, gp::Vector<ShaderFileEvent>& outEvents
) noexcept
{
    for (gp::USize i = 0u; i < root.files.size(); ++i)
    {
        root.files[i].seenInCurrentScan = false;
    }

    (void)gp::platform::FileSystem::iterateDirectoryRecursive(
        root.physicalDirectory,
        [&root, nowNs, emitEvents, &outEvents](const gp::platform::DirectoryEntry& entry) noexcept
            -> gp::platform::DirectoryVisitControl
    {
        if (!entry.stats.isFile())
        {
            return gp::platform::DirectoryVisitControl::Continue;
        }

        const gp::String virtualPath = mapPhysicalToVirtual(root, entry.path);
        const gp::UInt64 writeTimeNs = entry.stats.lastWriteTime.nanoseconds;
        const gp::UInt64 fileSize = entry.stats.size;

        for (gp::USize i = 0u; i < root.files.size(); ++i)
        {
            if (root.files[i].virtualPath == virtualPath)
            {
                root.files[i].seenInCurrentScan = true;
                if (root.files[i].lastWriteTimeNs != writeTimeNs || root.files[i].fileSize != fileSize)
                {
                    root.files[i].lastWriteTimeNs = writeTimeNs;
                    root.files[i].fileSize = fileSize;
                    if (emitEvents)
                    {
                        ShaderFileEvent event{};
                        event.kind = ShaderFileEventKind::Modified;
                        event.virtualPath = virtualPath;
                        event.timestampNs = nowNs;
                        outEvents.pushBack(std::move(event));
                    }
                }
                return gp::platform::DirectoryVisitControl::Continue;
            }
        }

        FileSnapshot snapshot{};
        snapshot.virtualPath = virtualPath;
        snapshot.lastWriteTimeNs = writeTimeNs;
        snapshot.fileSize = fileSize;
        snapshot.seenInCurrentScan = true;
        root.files.pushBack(std::move(snapshot));

        if (emitEvents)
        {
            ShaderFileEvent event{};
            event.kind = ShaderFileEventKind::Created;
            event.virtualPath = virtualPath;
            event.timestampNs = nowNs;
            outEvents.pushBack(std::move(event));
        }

        return gp::platform::DirectoryVisitControl::Continue;
    }
    );

    gp::USize writeIdx = 0u;
    for (gp::USize readIdx = 0u; readIdx < root.files.size(); ++readIdx)
    {
        if (root.files[readIdx].seenInCurrentScan)
        {
            if (writeIdx != readIdx)
            {
                root.files[writeIdx] = std::move(root.files[readIdx]);
            }
            ++writeIdx;
        }
        else if (emitEvents)
        {
            ShaderFileEvent event{};
            event.kind = ShaderFileEventKind::Deleted;
            event.virtualPath = root.files[readIdx].virtualPath;
            event.timestampNs = nowNs;
            outEvents.pushBack(std::move(event));
        }
    }

    if (writeIdx < root.files.size())
    {
        root.files.resize(writeIdx);
    }
}

}   // namespace gp::shaderc
