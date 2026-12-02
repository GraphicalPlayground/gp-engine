// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/HashingTypes.hpp"
#include "ShaderC.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep

namespace gp::shaderc
{

/// @brief Resolved shader source file returned by `IShaderIncludeResolver`.
/// @details Pairs canonical virtual path, UTF-8 source text, and precomputed SHA-256 content digest so callers can
///          immediately record transitive dependencies and compute Derived Data Cache keys without re-hashing.
struct ShaderIncludeFile
{
    /// @brief Canonical virtual path of the resolved file (e.g., `"/Engine/Shaders/Common.hlsli"`).
    gp::String virtualPath{};

    /// @brief UTF-8 shader source text.
    gp::String sourceText{};

    /// @brief SHA-256 digest of `sourceText` bytes.
    gp::hashing::Hash256 contentHash{};

    /// @brief Last-write timestamp in nanoseconds (`0` for purely in-memory virtual files).
    gp::UInt64 lastWriteTimestampNs{ 0ULL };

    /// @brief Reports whether this include record holds a valid canonical path and content digest.
    /// @return True when `virtualPath` is non-empty and `contentHash` is valid.
    [[nodiscard]] bool isValid() const noexcept
    {
        return !virtualPath.isEmpty() && contentHash.isValid();
    }
};

/// @brief Abstract virtual filesystem seam for resolving root shader files and `#include` directives.
/// @details Decouples shader frontends (DXC, preprocessors, unit tests) from physical disk layouts and future VFS
///          archive mounts (ADR-0044). Implementations must be safe for concurrent read-only `resolveInclude()` calls
///          from `gp::thread::JobSystem` worker threads.
class GP_SHADERC_API IShaderIncludeResolver
{
public:
    /// @brief Default constructor.
    IShaderIncludeResolver() noexcept = default;

    /// @brief Virtual destructor.
    virtual ~IShaderIncludeResolver() noexcept = default;

    IShaderIncludeResolver(const IShaderIncludeResolver&) = delete;
    IShaderIncludeResolver& operator=(const IShaderIncludeResolver&) = delete;
    IShaderIncludeResolver(IShaderIncludeResolver&&) = delete;
    IShaderIncludeResolver& operator=(IShaderIncludeResolver&&) = delete;

public:
    /// @brief Resolves `requestedPath` (absolute virtual path or relative to `requestingVirtualPath`) and loads its
    ///        source bytes and SHA-256 content digest.
    /// @param[in] requestedPath Include or root path as written in HLSL or `ShaderCompileRequest`.
    /// @param[in] requestingVirtualPath Canonical virtual path of the file containing the `#include` directive (empty
    ///            for root shaders).
    /// @param[out] outFile Receives the canonical path, source text, content hash, and timestamp on success.
    /// @return True if the file was resolved and read; false if not found or unreadable.
    [[nodiscard]] virtual bool resolveInclude(
        gp::StringView requestedPath, gp::StringView requestingVirtualPath, ShaderIncludeFile& outFile
    ) const noexcept = 0;

    /// @brief Normalizes `requestedPath` relative to `requestingVirtualPath` into a canonical virtual path without
    ///        reading file contents.
    /// @param[in] requestedPath Virtual or relative path to normalize.
    /// @param[in] requestingVirtualPath Canonical virtual path of the requesting file (optional).
    /// @param[out] outCanonicalPath Receives the normalized virtual path (forward slashes, `.` and `..` collapsed).
    /// @return True if normalization succeeded; false if the path is empty or escapes above root.
    [[nodiscard]] virtual bool canonicalizePath(
        gp::StringView requestedPath, gp::StringView requestingVirtualPath, gp::String& outCanonicalPath
    ) const noexcept = 0;

    /// @brief Queries whether a shader file exists at `virtualPath` (either in virtual overlay or mounted disk roots).
    /// @param[in] virtualPath Canonical virtual path to test.
    /// @return True if the file exists; false otherwise.
    [[nodiscard]] virtual bool exists(gp::StringView virtualPath) const noexcept = 0;
};

}   // namespace gp::shaderc
