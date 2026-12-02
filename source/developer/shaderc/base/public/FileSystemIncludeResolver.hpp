// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "IShaderIncludeResolver.hpp"
#include "ShaderC.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "threading/sync/SharedMutex.hpp"

namespace gp::shaderc
{

/// @brief Concrete `IShaderIncludeResolver` combining virtual mount points with an in-memory virtual file overlay.
/// @details Resolves virtual shader paths such as `"/Engine/Shaders/Common.hlsli"` and relative `#include` directives
///          (`"../Shared/BRDF.hlsli"`). Resolution priority:
///          1. In-memory virtual file overlay (generated headers, material graphs, unit test shaders).
///          2. Longest-matching virtual mount point backed by `gp::platform::FileSystem` (ADR-0060).
/// @note Thread-safe via `gp::thread::SharedMutex`: concurrent worker threads read in parallel while mounts and
///       virtual files can be updated safely from the main thread.
class GP_SHADERC_API FileSystemIncludeResolver final : public IShaderIncludeResolver
{
public:
    /// @brief Constructs an empty include resolver with no mounts or virtual files.
    FileSystemIncludeResolver() noexcept = default;

    /// @brief Destroys the resolver.
    virtual ~FileSystemIncludeResolver() noexcept override = default;

    FileSystemIncludeResolver(const FileSystemIncludeResolver&) = delete;
    FileSystemIncludeResolver& operator=(const FileSystemIncludeResolver&) = delete;
    FileSystemIncludeResolver(FileSystemIncludeResolver&&) = delete;
    FileSystemIncludeResolver& operator=(FileSystemIncludeResolver&&) = delete;

public:
    /// @brief Maps a logical virtual mount prefix (e.g., `"/Engine/Shaders"`) to a physical directory on disk.
    /// @details If `virtualMountPrefix` is already mounted, its physical directory is updated in place.
    /// @param[in] virtualMountPrefix Leading-slash virtual directory prefix (trailing slashes are normalized away).
    /// @param[in] physicalDirectory Physical OS directory path backing the mount.
    /// @return True if the mount was added or updated; false if either argument is empty or invalid.
    [[nodiscard]] bool mountDirectory(gp::StringView virtualMountPrefix, gp::StringView physicalDirectory) noexcept;

    /// @brief Removes an existing virtual mount prefix.
    /// @param[in] virtualMountPrefix Virtual prefix to unmount.
    /// @return True if an existing mount was removed; false if not found.
    bool unmountDirectory(gp::StringView virtualMountPrefix) noexcept;

    /// @brief Registers or replaces an in-memory virtual shader file that takes priority over disk mounts.
    /// @param[in] virtualPath Canonical virtual path (e.g., `"/Generated/Material.hlsli"`).
    /// @param[in] sourceText UTF-8 shader source contents.
    /// @return True if registered; false if `virtualPath` cannot be canonicalized.
    [[nodiscard]] bool addVirtualFile(gp::StringView virtualPath, gp::StringView sourceText) noexcept;

    /// @brief Removes an in-memory virtual file if present.
    /// @param[in] virtualPath Canonical virtual path to remove.
    /// @return True if removed; false if not found.
    bool removeVirtualFile(gp::StringView virtualPath) noexcept;

    /// @brief Removes all in-memory virtual files while preserving disk mounts.
    void clearVirtualFiles() noexcept;

    /// @brief Removes all disk mounts and all in-memory virtual files.
    void clearAll() noexcept;

    /// @brief Resolves a canonical virtual path to its physical filesystem path via the longest-matching mount.
    /// @param[in] virtualPath Canonical virtual path.
    /// @param[out] outPhysicalPath Receives the mapped physical path on success.
    /// @return True if a matching mount was found; false otherwise.
    [[nodiscard]] bool mapVirtualToPhysicalPath(gp::StringView virtualPath, gp::String& outPhysicalPath) const noexcept;

    /// @copydoc IShaderIncludeResolver::resolveInclude()
    [[nodiscard]] virtual bool resolveInclude(
        gp::StringView requestedPath, gp::StringView requestingVirtualPath, ShaderIncludeFile& outFile
    ) const noexcept override;

    /// @copydoc IShaderIncludeResolver::canonicalizePath()
    [[nodiscard]] virtual bool canonicalizePath(
        gp::StringView requestedPath, gp::StringView requestingVirtualPath, gp::String& outCanonicalPath
    ) const noexcept override;

    /// @copydoc IShaderIncludeResolver::exists()
    [[nodiscard]] virtual bool exists(gp::StringView virtualPath) const noexcept override;

private:
    /// @brief Physical mount point record.
    struct MountPoint
    {
        gp::String virtualPrefix{};
        gp::String physicalRoot{};
    };

    /// @brief In-memory virtual shader file entry with precomputed SHA-256 digest.
    struct VirtualFileEntry
    {
        gp::String virtualPath{};
        gp::String sourceText{};
        gp::hashing::Hash256 contentHash{};
    };

    /// @brief Finds the longest-matching mount for `canonicalPath` while holding `m_mutex`.
    /// @param[in] canonicalPath Normalized virtual path starting with `'/'`.
    /// @param[out] outPhysicalPath Receives the mapped physical path.
    /// @return True when a mount matches.
    [[nodiscard]] bool
        mapVirtualToPhysicalLocked(gp::StringView canonicalPath, gp::String& outPhysicalPath) const noexcept;

private:
    gp::Vector<MountPoint> m_mounts{};
    gp::Vector<VirtualFileEntry> m_virtualFiles{};
    mutable gp::thread::SharedMutex m_mutex{};
};

}   // namespace gp::shaderc
