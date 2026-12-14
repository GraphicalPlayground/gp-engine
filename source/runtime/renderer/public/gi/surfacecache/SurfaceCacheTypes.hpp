// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "scene/PackedView.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Sentinel card ID indicating no surface card is assigned.
inline constexpr UInt32 kInvalidSurfaceCardId = 0xFFFFFFFFu;

/// @brief Sentinel physical page slot indicating a card is currently evicted / non-resident.
inline constexpr UInt32 kInvalidSurfaceCachePage = 0xFFFFFFFFu;

/// @brief Configuration for `SurfaceCacheAtlas` physical pages and per-frame capture budgets.
struct SurfaceCacheAtlasDesc
{
    /// @brief Physical atlas width in texels (clamped to a multiple of `pageSize`, default `1024`).
    UInt32 atlasWidth{ 1024u };

    /// @brief Physical atlas height in texels (clamped to a multiple of `pageSize`, default `1024`).
    UInt32 atlasHeight{ 1024u };

    /// @brief Physical tile edge in texels (default `128` -> `8x8 = 64` tiles in a `1024x1024` atlas).
    UInt32 pageSize{ 128u };

    /// @brief Maximum card tiles captured per frame (strict per-frame card budget).
    UInt32 maxCapturedTilesPerFrame{ 8u };

    /// @brief Maximum total texels captured per frame (strict per-frame texel budget).
    UInt32 maxCapturedTexelsPerFrame{ 8u * 128u * 128u };
};

/// @brief GPU-visible world-space surface card record (64 bytes, mirrors `SurfaceCacheCardGpu` in
///        `SurfaceCacheCommon.hlsli`).
struct SurfaceCacheCardGpu
{
    /// @brief `xyz` = card world center, `w` = card half-depth along outward normal.
    Float32 worldCenterAndHalfDepth[4]{};

    /// @brief `xyz` = unit world right axis, `w` = card half-width.
    Float32 worldAxisXAndHalfWidth[4]{};

    /// @brief `xyz` = unit world up axis, `w` = card half-height.
    Float32 worldAxisYAndHalfHeight[4]{};

    /// @brief `xy` = atlas UV min, `zw` = atlas UV extent (`0, 0` when card is not resident).
    Float32 atlasUvMinAndScale[4]{};
};

static_assert(sizeof(SurfaceCacheCardGpu) == 64u, "SurfaceCacheCardGpu must be 64 bytes (16-byte aligned).");
static_assert(std::is_trivially_copyable_v<SurfaceCacheCardGpu>, "SurfaceCacheCardGpu is uploaded raw.");

/// @brief GPU-to-CPU surface-cache feedback entry (8 bytes, mirrors `SurfaceCacheFeedbackEntry`).
struct SurfaceCacheFeedbackEntry
{
    /// @brief Card index in `SurfaceCacheAtlas`.
    UInt32 cardId{ kInvalidSurfaceCardId };

    /// @brief Low 16 bits = desired tile resolution, high 16 bits = quantized priority weight.
    UInt32 desiredResAndPriority{ 0u };
};

static_assert(sizeof(SurfaceCacheFeedbackEntry) == 8u, "SurfaceCacheFeedbackEntry must be 8 bytes.");
static_assert(std::is_trivially_copyable_v<SurfaceCacheFeedbackEntry>, "SurfaceCacheFeedbackEntry is read back raw.");

/// @brief Packs desired resolution and priority into `SurfaceCacheFeedbackEntry::desiredResAndPriority`.
/// @param[in] desiredResolution Desired tile resolution in texels.
/// @param[in] priorityWeight Quantized priority weight `[0, 65535]`.
/// @return Packed 32-bit field.
[[nodiscard]] constexpr UInt32
    packSurfaceCacheFeedback(const UInt32 desiredResolution, const UInt32 priorityWeight) noexcept
{
    return (desiredResolution & 0xFFFFu) | ((priorityWeight & 0xFFFFu) << 16u);
}

/// @brief One prioritized card capture job emitted by `SurfaceCacheAtlas::selectCaptureJobs()`.
struct SurfaceCacheCaptureJob
{
    /// @brief Card index in `SurfaceCacheAtlas`.
    UInt32 cardId{ kInvalidSurfaceCardId };

    /// @brief Owning scene instance key.
    UInt32 instanceKey{ 0u };

    /// @brief Allocated physical atlas page slot index.
    UInt32 pageSlot{ kInvalidSurfaceCachePage };

    /// @brief Physical atlas pixel origin X.
    UInt32 pageOriginX{ 0u };

    /// @brief Physical atlas pixel origin Y.
    UInt32 pageOriginY{ 0u };

    /// @brief Capture tile resolution in texels (`pageSize`).
    UInt32 resolution{ 128u };

    /// @brief Computed selection priority (higher = captured earlier).
    Float32 priority{ 0.0f };

    /// @brief Multi-view Virtual Geometry `PackedView` (P3.1) for orthographic Reverse-Z card rasterization.
    rendercore::PackedView packedView{};
};

/// @brief Telemetry snapshot for `SurfaceCacheAtlas`.
struct SurfaceCacheStats
{
    /// @brief Total live cards tracked across all registered instances.
    UInt32 totalCardCount{ 0u };

    /// @brief Number of cards currently holding a resident physical atlas page.
    UInt32 residentCardCount{ 0u };

    /// @brief Number of physical atlas pages currently occupied.
    UInt32 allocatedPageCount{ 0u };

    /// @brief Total physical atlas page capacity.
    UInt32 maxPageCount{ 0u };

    /// @brief Number of cards still marked dirty after the last capture selection.
    UInt32 dirtyCardCount{ 0u };

    /// @brief Number of card tiles scheduled for capture on the most recent frame (`<= maxCapturedTilesPerFrame`).
    UInt32 capturedCardsThisFrame{ 0u };

    /// @brief Total texels scheduled for capture on the most recent frame (`<= maxCapturedTexelsPerFrame`).
    UInt32 capturedTexelsThisFrame{ 0u };

    /// @brief Number of dirty cards deferred to subsequent frames due to per-frame capture budget limits.
    UInt32 budgetDeferredCardCount{ 0u };

    /// @brief Number of GPU feedback requests processed on the most recent `processFeedback()` call.
    UInt32 feedbackRequestsProcessed{ 0u };

    /// @brief Number of physical pages evicted via LRU during the most recent `selectCaptureJobs()`.
    UInt32 evictedPagesThisFrame{ 0u };
};

/// @brief GPU-visible directional light parameters for surface-cache direct lighting (48 bytes, mirrors
///        `SurfaceCacheDirectLighting.hlsl`).
struct SurfaceCacheDirectionalLightGpu
{
    /// @brief `xyz` = unit world direction toward light, `w` = SDF shadow ray origin bias (world units).
    Float32 directionAndShadowBias[4]{ 0.0f, 1.0f, 0.0f, 0.05f };

    /// @brief `rgb` = linear light radiance, `w` = maximum SDF shadow trace distance (world units).
    Float32 radianceAndMaxShadowDist[4]{ 1.0f, 1.0f, 1.0f, 32.0f };

    /// @brief `rgb` = ambient/sky radiance fallback, `w` = shadow mode (`0` = Global SDF trace, `1` = unshadowed).
    Float32 skyRadianceAndShadowMode[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
};

static_assert(sizeof(SurfaceCacheDirectionalLightGpu) == 48u, "SurfaceCacheDirectionalLightGpu must be 48 bytes.");
static_assert(
    std::is_trivially_copyable_v<SurfaceCacheDirectionalLightGpu>, "SurfaceCacheDirectionalLightGpu is uploaded raw."
);

/// @brief GPU-visible dispatch parameters for surface-cache multi-bounce radiosity (32 bytes, mirrors
///        `SurfaceCacheRadiosity.hlsl`).
struct SurfaceCacheRadiosityParamsGpu
{
    /// @brief `x` = atlas width, `y` = atlas height, `z` = page size, `w` = card count.
    UInt32 atlasAndCardParams[4]{};

    /// @brief `x` = hemisphere rays per texel, `y` = max trace steps, `z` = bounce index, `w` = SDF level count.
    UInt32 traceAndBounceParams[4]{};

    /// @brief `rgb` = sky radiance returned on hemisphere ray miss, `w` = ray origin normal bias (world units).
    Float32 skyRadianceAndRayBias[4]{ 0.0f, 0.0f, 0.0f, 0.08f };

    /// @brief `x` = maximum hemisphere trace distance, `y` = indirect bounce energy clamp, `zw` = reserved.
    Float32 maxTraceDistAndClamp[4]{ 16.0f, 16.0f, 0.0f, 0.0f };
};

static_assert(sizeof(SurfaceCacheRadiosityParamsGpu) == 64u, "SurfaceCacheRadiosityParamsGpu must be 64 bytes.");
static_assert(
    std::is_trivially_copyable_v<SurfaceCacheRadiosityParamsGpu>, "SurfaceCacheRadiosityParamsGpu is uploaded raw."
);

/// @brief One resident card tile entry for batched surface-cache lighting dispatches.
struct SurfaceCacheResidentCardDispatch
{
    /// @brief Card index in `SurfaceCacheAtlas`.
    UInt32 cardId{ kInvalidSurfaceCardId };

    /// @brief Physical atlas pixel origin X.
    UInt32 pageOriginX{ 0u };

    /// @brief Physical atlas pixel origin Y.
    UInt32 pageOriginY{ 0u };

    /// @brief Tile edge resolution in texels (`pageSize`).
    UInt32 resolution{ 128u };
};

}   // namespace gp::renderer
