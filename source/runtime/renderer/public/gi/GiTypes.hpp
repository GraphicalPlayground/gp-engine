// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

class GiSceneData;

/// @brief Global illumination method selected by `r.Gi.Method`.
enum class GiMethod : UInt8
{
    /// @brief Dynamic GI disabled; baseline shading uses SSAO and procedural sky IBL.
    None = 0u,

    /// @brief Screen-space global illumination over depth and G-buffer/VisBuffer history.
    SSGI = 1u,

    /// @brief Full dynamic GI (clipmaps, SDFs, surface cache, screen probes, radiance cache).
    Dynamic = 2u,

    /// @brief Live hybrid path tracing reference (`DeferredPathTrace.hlsl`).
    PathTraced = 3u
};

/// @brief Returns the canonical text name of `method` (`"None"`, `"SSGI"`, `"Dynamic"`, `"PathTraced"`).
/// @param[in] method Global illumination method.
/// @return Null-terminated static string.
[[nodiscard]] GP_RENDERER_API const char* toString(GiMethod method) noexcept;

/// @brief Parses a global illumination method name (case-insensitive) or numeric index (`"0"`..`"3"`).
/// @param[in] text Input text to parse.
/// @param[out] outMethod Receives the parsed method on success (unchanged on failure).
/// @return True when `text` matched a valid `GiMethod`; false otherwise.
[[nodiscard]] GP_RENDERER_API bool tryParseGiMethod(gp::StringView text, GiMethod& outMethod) noexcept;

/// @brief Reports whether `method` allocates and maintains persistent `GiSceneData` state.
/// @param[in] method Global illumination method.
/// @return True for `GiMethod::SSGI` and `GiMethod::Dynamic`; false for `GiMethod::None` and `GiMethod::PathTraced`.
[[nodiscard]] constexpr bool requiresGiSceneState(const GiMethod method) noexcept
{
    return (method == GiMethod::SSGI) || (method == GiMethod::Dynamic);
}

/// @brief Reads the active `r.Gi.Method` console variable snapshot on the render thread.
/// @details Falls back to `GiMethod::None` if the cvar holds an unrecognized string.
/// @return Resolved `GiMethod`.
[[nodiscard]] GP_RENDERER_API GiMethod getConfiguredGiMethod() noexcept;

/// @brief Updates the active `r.Gi.Method` console variable and synchronizes the render-thread snapshot.
/// @param[in] method New global illumination method to activate.
GP_RENDERER_API void setConfiguredGiMethod(GiMethod method) noexcept;

/// @brief Per-frame telemetry snapshot for `GiSceneExtension` (editor diagnostics and unit tests).
struct GiSceneStats
{
    /// @brief Active GI method driving this frame.
    GiMethod activeMethod{ GiMethod::None };

    /// @brief True while persistent `GiSceneData` is allocated.
    bool isSceneDataAllocated{ false };

    /// @brief True while the persistent GPU state buffer is allocated.
    bool hasGpuStateBuffer{ false };

    /// @brief Number of live `RenderScene` instances currently mirrored by `GiSceneData`.
    UInt32 trackedInstanceCount{ 0u };

    /// @brief Number of dirty instance bounds records observed during the last `onSceneUpdate`.
    UInt32 dirtyBoundsCount{ 0u };

    /// @brief Number of active per-view GI state entries currently retained.
    UInt32 viewStateCount{ 0u };

    /// @brief Monotonic counter incremented each time `GiSceneData` is allocated (tracks toggle lifecycles).
    UInt32 allocationGeneration{ 0u };
};

/// @brief Per-frame blackboard contract published by `GiSceneExtension::preRender()`.
/// @details Downstream GI passes (clipmaps, SDFs, surface cache, tracing, probes, reflections, translucency) read
///          persistent GI state exclusively through this contract rather than `DeferredRenderer` members.
struct GiFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(GiFrameData);

    /// @brief GI method active for this frame.
    GiMethod method{ GiMethod::None };

    /// @brief True when `sceneData` is allocated and synced for this frame.
    bool isActive{ false };

    /// @brief Number of tracked instances mirrored in `sceneData`.
    UInt32 trackedInstanceCount{ 0u };

    /// @brief Number of dirty bounds records captured for this frame's invalidation passes.
    UInt32 dirtyBoundsCount{ 0u };

    /// @brief Number of views registered for this frame.
    UInt32 viewCount{ 0u };

    /// @brief Render-graph frame index observed by `preRender`.
    UInt64 frameIndex{ 0ULL };

    /// @brief Imported persistent GI scene state buffer, or invalid when GI scene state is inactive.
    gp::rdg::RDGBufferHandle sceneStateBuffer{};

    /// @brief Non-owning pointer to persistent `GiSceneData` for the frame, or null when inactive.
    GiSceneData* sceneData{ nullptr };
};

}   // namespace gp::renderer
