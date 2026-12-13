// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief `PackedView::hzbIndex` of a view that has no Hi-Z: its occlusion test never runs
///        (`GP_PACKED_VIEW_NO_HZB`).
inline constexpr UInt32 kPackedViewNoHzb = 0xFFFFFFFFu;

/// @brief `PackedView::viewFlags` bit: clusters this view classifies as small go to the software-raster list
///        (`GP_PACKED_VIEW_FLAG_SW_RASTER`).
/// @details Only a view drawn by the compute software rasterizer sets it; every other view draws all of its clusters
///          with the hardware rasterizer.
inline constexpr UInt32 kPackedViewFlagSwRaster = 1u << 0u;

/// @brief One view a multi-view culling dispatch tests against (288 bytes, std430).
/// @details Culling used to read its view from loose shader constants, so one dispatch could serve one view. A
///          `StructuredBuffer<PackedView>` lets one dispatch serve many: every work item carries a view index and
///          reads its matrices, viewport, LOD scale and Hi-Z from this record. The main camera and each shadow cascade
///          are one record each. Matrices are column-major (`toGpuColumnMajor`), Reverse-Z, unjittered.
///          Mirrors `PackedView` in `/Engine/RenderCore/scene/PackedView.hlsli`.
struct PackedView
{
public:
    Float32 viewProj[16]{};                ///< View-projection the frustum, cone and subpixel tests use.
    Float32 hzbViewProj[16]{};             ///< View-projection the Hi-Z was built with (previous frame in pass 1).
    Float32 frustumPlanes[6][4]{};         ///< Six inward unit planes `(normal, distance)` of `viewProj`.
    Float32 cameraPosition[4]{};           ///< `xyz`: world-space LOD origin and normal-cone eye; `w`: unused.
    Float32 viewportSize[4]{};             ///< `xy`: render size in pixels; `zw`: Hi-Z mip-0 size in texels.
    Float32 lodParams[4]{};                ///< `x`: projection scale (pixels per unit at distance 1); `y`: pixel error.
    UInt32 cullFlags{ 0u };                ///< Enabled culling tests (the renderer's `ClusterCullFlags` bits).
    UInt32 viewFlags{ 0u };                ///< `kPackedViewFlag*` bits.
    UInt32 hzbIndex{ kPackedViewNoHzb };   ///< Hi-Z this view tests against, or `kPackedViewNoHzb`.
    UInt32 hzbMaxMip{ 0u };                ///< Coarsest Hi-Z mip the occlusion test may sample.
};

static_assert(sizeof(PackedView) == 288u, "PackedView must match PackedView.hlsli (288 bytes).");
static_assert(offsetof(PackedView, hzbViewProj) == 64u);
static_assert(offsetof(PackedView, frustumPlanes) == 128u);
static_assert(offsetof(PackedView, cameraPosition) == 224u);
static_assert(offsetof(PackedView, viewportSize) == 240u);
static_assert(offsetof(PackedView, lodParams) == 256u);
static_assert(offsetof(PackedView, cullFlags) == 272u);
static_assert(offsetof(PackedView, hzbMaxMip) == 284u);
static_assert(std::is_trivially_copyable_v<PackedView>);

}   // namespace gp::rendercore
