// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderCompileDesc.hpp"
#include "ShaderDiagnostic.hpp"

namespace gp::shaderc
{

/// @brief Opaque monotonic handle identifying a shader registered for hot-reload tracking.
using ShaderHandleId = gp::UInt64;

/// @brief Sentinel handle representing an unregistered or invalid tracked shader.
inline constexpr ShaderHandleId kInvalidShaderHandleId = 0ULL;

/// @brief Configuration parameters governing debounce coalescing and content-hash filtering for hot reload.
struct ShaderHotReloadConfig
{
    /// @brief Coalescing debounce window in nanoseconds (default `100 ms`) to absorb multi-event editor save storms.
    gp::UInt64 debounceWindowNs{ 100'000'000ULL };

    /// @brief When true, hashes modified files before recompiling and skips timestamp-only no-op saves.
    bool enableContentHashFilter{ true };
};

/// @brief Frame-boundary notification emitted when a tracked shader successfully recompiles with new bytecode.
struct ShaderHotReloadEvent
{
    /// @brief Tracked shader handle whose bytecode was updated.
    ShaderHandleId handleId{ kInvalidShaderHandleId };

    /// @brief Logical shader key registered in `ShaderDependencyGraph`.
    gp::String shaderKey{};

    /// @brief Monotonically incremented shader generation counter (`>= 2` for hot-reloaded revisions).
    gp::UInt32 generation{ 0u };

    /// @brief Newly compiled bytecode, reflection data, and dependencies ready for RHI swap.
    ShaderCompileResult result{};
};

/// @brief Frame-boundary notification emitted when a hot-reload recompile fails (last-known-good shader remains
/// active).
struct ShaderHotReloadErrorEvent
{
    /// @brief Tracked shader handle whose recompile failed.
    ShaderHandleId handleId{ kInvalidShaderHandleId };

    /// @brief Logical shader key registered in `ShaderDependencyGraph`.
    gp::String shaderKey{};

    /// @brief Current generation counter of the preserved last-known-good shader.
    gp::UInt32 preservedGeneration{ 0u };

    /// @brief Structured compiler error and warning diagnostics for logging or editor overlays.
    ShaderDiagnosticList diagnostics{};
};

/// @brief Cumulative telemetry counters exposed by `ShaderHotReloadManager`.
struct ShaderHotReloadStats
{
    /// @brief Raw file-change events ingested from `IShaderFileWatcher` or `notifyFileChanged()`.
    gp::UInt64 fileEventsReceived{ 0ULL };

    /// @brief Rapid duplicate events coalesced within the debounce window.
    gp::UInt64 debouncedEvents{ 0ULL };

    /// @brief File events skipped because their SHA-256 content digest was unchanged.
    gp::UInt64 unchangedHashSkips{ 0ULL };

    /// @brief Total individual shader recompilations triggered by dependency graph fan-out.
    gp::UInt64 recompilesTriggered{ 0ULL };

    /// @brief Recompilations that succeeded and queued a `ShaderHotReloadEvent`.
    gp::UInt64 reloadsSucceeded{ 0ULL };

    /// @brief Recompilations that failed and preserved the last-known-good shader.
    gp::UInt64 reloadsFailed{ 0ULL };
};

}   // namespace gp::shaderc
