// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "FileSystemIncludeResolver.hpp"
#include "hashing/Sha256.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "threading/sync/SharedLock.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Computes a FIPS 180-4 SHA-256 digest over UTF-8 source text.
/// @param[in] text Source text view.
/// @return 256-bit content digest.
[[nodiscard]] gp::hashing::Hash256 computeSourceHash(const gp::StringView text) noexcept
{
    gp::hashing::Sha256 hasher{};
    if (!text.isEmpty())
    {
        hasher.update(text.data(), text.size());
    }
    return hasher.finalize();
}

/// @brief Collapses a forward/backslash-separated path into canonical `"/a/b/c"` form, rejecting escapes above root.
/// @param[in] rawPath Input path string (slashes may be `'/'` or `'\\'`).
/// @param[out] outCanonical Receives canonical leading-slash path (no trailing slash unless root `"/"`).
/// @return True on success; false if `rawPath` is empty or `..` escapes above root.
[[nodiscard]] bool normalizeVirtualPath(const gp::StringView rawPath, gp::String& outCanonical) noexcept
{
    if (rawPath.isEmpty())
    {
        return false;
    }

    gp::Vector<gp::StringView> segments{};
    gp::USize cursor = 0u;
    const gp::USize length = rawPath.size();

    while (cursor < length)
    {
        while ((cursor < length) && ((rawPath[cursor] == '/') || (rawPath[cursor] == '\\')))
        {
            ++cursor;
        }
        if (cursor >= length)
        {
            break;
        }

        gp::USize segEnd = cursor;
        while ((segEnd < length) && (rawPath[segEnd] != '/') && (rawPath[segEnd] != '\\'))
        {
            ++segEnd;
        }

        const gp::StringView segment(rawPath.data() + cursor, segEnd - cursor);
        if (segment == gp::StringView("."))
        {
            // No-op current directory token.
        }
        else if (segment == gp::StringView(".."))
        {
            if (segments.isEmpty())
            {
                // Reject path traversal escaping above virtual root.
                return false;
            }
            segments.popBack();
        }
        else
        {
            segments.pushBack(segment);
        }

        cursor = segEnd;
    }

    if (segments.isEmpty())
    {
        return false;
    }

    outCanonical.clear();
    for (const gp::StringView segment: segments)
    {
        outCanonical.pushBack('/');
        outCanonical.append(segment);
    }
    return true;
}

/// @brief Strips trailing `'/'` and `'\\'` characters from a physical directory path.
/// @param[in] physicalDir Input physical directory path.
/// @return Cleaned `gp::String`.
[[nodiscard]] gp::String trimTrailingSeparators(const gp::StringView physicalDir) noexcept
{
    gp::USize len = physicalDir.size();
    while ((len > 0u) && ((physicalDir[len - 1u] == '/') || (physicalDir[len - 1u] == '\\')))
    {
        --len;
    }
    return gp::String(gp::StringView(physicalDir.data(), len));
}

/// @brief Extracts the parent directory portion of a canonical virtual path (e.g. `"/Engine/Shaders/A.hlsl"` ->
///        `"/Engine/Shaders"`).
/// @param[in] canonicalFilePath Canonical file path starting with `'/'`.
/// @return Directory prefix view, or `"/"` if the file sits directly at root.
[[nodiscard]] gp::StringView extractVirtualDirectory(const gp::StringView canonicalFilePath) noexcept
{
    for (gp::USize i = canonicalFilePath.size(); i > 0u; --i)
    {
        const char ch = canonicalFilePath[i - 1u];
        if ((ch == '/') || (ch == '\\'))
        {
            if (i == 1u)
            {
                return gp::StringView("/");
            }
            return gp::StringView(canonicalFilePath.data(), i - 1u);
        }
    }
    return gp::StringView{};
}

}   // namespace

bool FileSystemIncludeResolver::mountDirectory(
    const gp::StringView virtualMountPrefix, const gp::StringView physicalDirectory
) noexcept
{
    gp::String canonicalPrefix{};
    if (!normalizeVirtualPath(virtualMountPrefix, canonicalPrefix) || physicalDirectory.isEmpty())
    {
        return false;
    }

    gp::String cleanedPhysical = trimTrailingSeparators(physicalDirectory);
    if (cleanedPhysical.isEmpty())
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    for (MountPoint& mount: m_mounts)
    {
        if (mount.virtualPrefix == canonicalPrefix)
        {
            mount.physicalRoot = std::move(cleanedPhysical);
            return true;
        }
    }

    MountPoint newMount{};
    newMount.virtualPrefix = std::move(canonicalPrefix);
    newMount.physicalRoot = std::move(cleanedPhysical);
    m_mounts.pushBack(std::move(newMount));
    return true;
}

bool FileSystemIncludeResolver::unmountDirectory(const gp::StringView virtualMountPrefix) noexcept
{
    gp::String canonicalPrefix{};
    if (!normalizeVirtualPath(virtualMountPrefix, canonicalPrefix))
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    for (gp::USize i = 0u; i < m_mounts.size(); ++i)
    {
        if (m_mounts[i].virtualPrefix == canonicalPrefix)
        {
            m_mounts.erase(m_mounts.begin() + static_cast<gp::ISize>(i));
            return true;
        }
    }
    return false;
}

bool FileSystemIncludeResolver::addVirtualFile(
    const gp::StringView virtualPath, const gp::StringView sourceText
) noexcept
{
    gp::String canonicalPath{};
    if (!normalizeVirtualPath(virtualPath, canonicalPath))
    {
        return false;
    }

    const gp::hashing::Hash256 digest = computeSourceHash(sourceText);

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    for (VirtualFileEntry& entry: m_virtualFiles)
    {
        if (entry.virtualPath == canonicalPath)
        {
            entry.sourceText = gp::String(sourceText);
            entry.contentHash = digest;
            return true;
        }
    }

    VirtualFileEntry entry{};
    entry.virtualPath = std::move(canonicalPath);
    entry.sourceText = gp::String(sourceText);
    entry.contentHash = digest;
    m_virtualFiles.pushBack(std::move(entry));
    return true;
}

bool FileSystemIncludeResolver::removeVirtualFile(const gp::StringView virtualPath) noexcept
{
    gp::String canonicalPath{};
    if (!normalizeVirtualPath(virtualPath, canonicalPath))
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    for (gp::USize i = 0u; i < m_virtualFiles.size(); ++i)
    {
        if (m_virtualFiles[i].virtualPath == canonicalPath)
        {
            m_virtualFiles.erase(m_virtualFiles.begin() + static_cast<gp::ISize>(i));
            return true;
        }
    }
    return false;
}

void FileSystemIncludeResolver::clearVirtualFiles() noexcept
{
    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    m_virtualFiles.clear();
}

void FileSystemIncludeResolver::clearAll() noexcept
{
    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    m_mounts.clear();
    m_virtualFiles.clear();
}

bool FileSystemIncludeResolver::mapVirtualToPhysicalPath(
    const gp::StringView virtualPath, gp::String& outPhysicalPath
) const noexcept
{
    gp::String canonicalPath{};
    if (!normalizeVirtualPath(virtualPath, canonicalPath))
    {
        return false;
    }

    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    return mapVirtualToPhysicalLocked(canonicalPath.view(), outPhysicalPath);
}

bool FileSystemIncludeResolver::canonicalizePath(
    const gp::StringView requestedPath, const gp::StringView requestingVirtualPath, gp::String& outCanonicalPath
) const noexcept
{
    if (requestedPath.isEmpty())
    {
        return false;
    }

    const bool isAbsolute = (requestedPath[0u] == '/') || (requestedPath[0u] == '\\');
    if (isAbsolute || requestingVirtualPath.isEmpty())
    {
        return normalizeVirtualPath(requestedPath, outCanonicalPath);
    }

    gp::String requestingCanonical{};
    if (!normalizeVirtualPath(requestingVirtualPath, requestingCanonical))
    {
        return false;
    }

    const gp::StringView baseDir = extractVirtualDirectory(requestingCanonical.view());
    gp::String combined{};
    combined.reserve(baseDir.size() + requestedPath.size() + 1u);
    combined.append(baseDir);
    if (!baseDir.isEmpty() && (baseDir[baseDir.size() - 1u] != '/'))
    {
        combined.pushBack('/');
    }
    combined.append(requestedPath);

    return normalizeVirtualPath(combined.view(), outCanonicalPath);
}

bool FileSystemIncludeResolver::resolveInclude(
    const gp::StringView requestedPath, const gp::StringView requestingVirtualPath, ShaderIncludeFile& outFile
) const noexcept
{
    outFile = ShaderIncludeFile{};

    gp::String canonicalPath{};
    if (!canonicalizePath(requestedPath, requestingVirtualPath, canonicalPath))
    {
        return false;
    }

    gp::String physicalPath{};
    {
        gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);

        // Priority 1: In-memory virtual file overlay.
        for (const VirtualFileEntry& entry: m_virtualFiles)
        {
            if (entry.virtualPath == canonicalPath)
            {
                outFile.virtualPath = entry.virtualPath;
                outFile.sourceText = entry.sourceText;
                outFile.contentHash = entry.contentHash;
                outFile.lastWriteTimestampNs = 0ULL;
                return true;
            }
        }

        // Priority 2: Longest-matching physical mount point.
        if (!mapVirtualToPhysicalLocked(canonicalPath.view(), physicalPath))
        {
            return false;
        }
    }

    // Perform OS file I/O outside the lock so concurrent workers do not stall mount reads.
    gp::String loadedText{};
    const gp::Expected<gp::USize, gp::platform::FileError> readResult =
        gp::platform::FileSystem::readAllText(physicalPath.view(), loadedText);
    if (!readResult.hasValue())
    {
        return false;
    }

    gp::UInt64 lastWriteNs = 0ULL;
    const gp::Expected<gp::platform::FileStats, gp::platform::FileError> statsResult =
        gp::platform::FileSystem::getStats(physicalPath.view());
    if (statsResult.hasValue())
    {
        lastWriteNs = statsResult.value().lastWriteTime.nanoseconds;
    }

    outFile.virtualPath = std::move(canonicalPath);
    outFile.contentHash = computeSourceHash(loadedText.view());
    outFile.sourceText = std::move(loadedText);
    outFile.lastWriteTimestampNs = lastWriteNs;
    return true;
}

bool FileSystemIncludeResolver::exists(const gp::StringView virtualPath) const noexcept
{
    gp::String canonicalPath{};
    if (!normalizeVirtualPath(virtualPath, canonicalPath))
    {
        return false;
    }

    gp::String physicalPath{};
    {
        gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
        for (const VirtualFileEntry& entry: m_virtualFiles)
        {
            if (entry.virtualPath == canonicalPath)
            {
                return true;
            }
        }

        if (!mapVirtualToPhysicalLocked(canonicalPath.view(), physicalPath))
        {
            return false;
        }
    }

    return gp::platform::FileSystem::isFile(physicalPath.view());
}

bool FileSystemIncludeResolver::mapVirtualToPhysicalLocked(
    const gp::StringView canonicalPath, gp::String& outPhysicalPath
) const noexcept
{
    const MountPoint* bestMount = nullptr;
    gp::USize bestPrefixLen = 0u;

    for (const MountPoint& mount: m_mounts)
    {
        const gp::StringView prefix = mount.virtualPrefix.view();
        if (canonicalPath.size() <= prefix.size())
        {
            continue;
        }
        if (canonicalPath[prefix.size()] != '/')
        {
            continue;
        }
        if (gp::StringView(canonicalPath.data(), prefix.size()) == prefix)
        {
            if (prefix.size() > bestPrefixLen)
            {
                bestPrefixLen = prefix.size();
                bestMount = &mount;
            }
        }
    }

    if (bestMount == nullptr)
    {
        return false;
    }

    const gp::StringView relativeSuffix(canonicalPath.data() + bestPrefixLen, canonicalPath.size() - bestPrefixLen);
    outPhysicalPath.clear();
    outPhysicalPath.reserve(bestMount->physicalRoot.size() + relativeSuffix.size());
    outPhysicalPath.append(bestMount->physicalRoot.view());
    outPhysicalPath.append(relativeSuffix);
    return true;
}

}   // namespace gp::shaderc
