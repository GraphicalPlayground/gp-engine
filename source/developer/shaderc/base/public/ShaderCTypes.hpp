// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/HashingTypes.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep

namespace gp::shaderc
{

/// @brief Records a single source or `#include` file consumed while compiling a shader.
/// @details Used to compute transitive Derived Data Cache keys and populate the hot-reload reverse dependency graph.
struct ShaderSourceDependency
{
    /// @brief Canonical virtual path of the shader file (e.g., `"/Engine/Shaders/Common.hlsli"`).
    gp::String virtualPath{};

    /// @brief SHA-256 content digest of the file bytes at compilation time.
    gp::hashing::Hash256 contentHash{};

    /// @brief Monotonic or OS last-write timestamp in nanoseconds (advisory fast-path for file-watch filtering).
    gp::UInt64 lastWriteTimestampNs{ 0ULL };

    /// @brief Compares two dependency records by virtual path and content hash.
    /// @param[in] rhs Dependency record to compare against.
    /// @return True when both path and content hash match.
    [[nodiscard]] bool operator==(const ShaderSourceDependency& rhs) const noexcept
    {
        return (virtualPath == rhs.virtualPath) && (contentHash == rhs.contentHash);
    }
};

/// @brief Per-compilation timing and artifact telemetry returned inside `ShaderCompileResult`.
struct ShaderCompileStats
{
    /// @brief Total wall-clock compilation duration in nanoseconds (excluding cache hits).
    gp::UInt64 compileTimeNs{ 0ULL };

    /// @brief Derived Data Cache lookup duration in nanoseconds.
    gp::UInt64 cacheLookupTimeNs{ 0ULL };

    /// @brief Size of the emitted backend bytecode payload in bytes.
    gp::UInt64 bytecodeSizeBytes{ 0ULL };

    /// @brief Total number of diagnostics (errors + warnings + notes) produced.
    gp::UInt32 diagnosticCount{ 0u };

    /// @brief True when the result was served from the Derived Data Cache instead of invoking the compiler backend.
    bool wasCacheHit{ false };

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Stats struct to compare against.
    /// @return True when all telemetry fields match.
    [[nodiscard]] constexpr bool operator==(const ShaderCompileStats& rhs) const noexcept = default;
};

}   // namespace gp::shaderc
