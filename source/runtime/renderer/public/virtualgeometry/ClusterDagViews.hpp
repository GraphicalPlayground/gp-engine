// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/CullingViewParams.hpp"
#include "geometry/VisibleCluster.hpp"
#include "Renderer.hpp"
#include "scene/PackedView.hpp"   // IWYU pragma: export
#include "virtualgeometry/ClusterCulling.hpp"

namespace gp::renderer
{

/// @brief Most views one cluster DAG traversal serves (main camera + shadow cascades today).
/// @details Sizes the per-view draw count slots. A traversal seeds `instanceCount * viewCount` roots, and every view
///          owns one slice of `maxVisibleClusters` hardware draw arguments.
inline constexpr UInt32 kClusterDagMaxViews = 8u;

/// @brief Number of `UInt32` entries in `ClusterIndirectCounts` once the DAG views' draw counts follow the header.
/// @details The first `kClusterCullCountSlotCount` words keep the single-view layout (view 0 counts in
///          `kClusterCullCountSlotVisible`); views `1 .. kClusterDagMaxViews - 1` append one word each.
inline constexpr UInt32 kClusterDagCountSlotCount = kClusterCullCountSlotCount + kClusterDagMaxViews - 1u;

/// @brief Lower bound of the LOD pixel-error threshold: finer cuts would traverse to the leaves on every node.
inline constexpr Float32 kClusterDagMinPixelsPerEdge = 0.05f;

/// @brief LOD projection scale used when the view has no usable field of view or height (pixels per world unit).
inline constexpr Float32 kClusterDagFallbackProjScale = 500.0f;

static_assert(
    kClusterDagMaxViews <= rendercore::kVisibleClusterViewMask + 1u,
    "Every DAG view index must fit in the view bits of VisibleCluster::flags."
);

/// @brief Returns the `ClusterIndirectCounts` slot holding the hardware draw count of DAG view `viewIndex`.
/// @details View 0 keeps the single-view slot, so every main-view consumer reads the same count as before; views
///          past it follow the header. Mirrors `getClusterDagViewCountSlot` in `ClusterDagTraverse.hlsl`.
/// @param[in] viewIndex View index in `[0, kClusterDagMaxViews)`.
/// @return The `UInt32` slot index.
[[nodiscard]] constexpr UInt32 getClusterDagViewCountSlot(const UInt32 viewIndex) noexcept
{
    return (viewIndex == 0u) ? kClusterCullCountSlotVisible : (kClusterCullCountSlotCount + viewIndex - 1u);
}

/// @brief Extra pixel error each farther shadow cascade tolerates (cascade `c` uses `1 + c * step` times the base).
inline constexpr Float32 kClusterDagCascadeErrorScaleStep = 0.75f;

/// @brief Returns the LOD pixel error of shadow cascade `cascadeIndex`.
/// @details Farther cascades cover more world per texel, so they accept a coarser cut of the same camera-relative LOD.
/// @param[in] baseMaxPixelsPerEdge Pixel error of the main view.
/// @param[in] cascadeIndex Cascade index (0 is the nearest).
/// @return `baseMaxPixelsPerEdge * (1 + cascadeIndex * kClusterDagCascadeErrorScaleStep)`.
[[nodiscard]] constexpr Float32
    getClusterDagCascadeMaxPixelsPerEdge(const Float32 baseMaxPixelsPerEdge, const UInt32 cascadeIndex) noexcept
{
    return baseMaxPixelsPerEdge * (1.0f + static_cast<Float32>(cascadeIndex) * kClusterDagCascadeErrorScaleStep);
}

/// @brief Packs one view of a cluster DAG traversal.
/// @details `lodParams.x` is the screen projection scale `viewportHeight / (2 * tanHalfFov)` (or
///          `kClusterDagFallbackProjScale` for a degenerate view); `lodParams.y` clamps `maxPixelsPerEdge` to at least
///          `kClusterDagMinPixelsPerEdge`. A view that tests `ClusterCullFlags::HZB` reads Hi-Z 0 (the one the
///          traversal binds); any other view gets `kPackedViewNoHzb`.
/// @note Pure CPU math: no allocation, no GPU state.
/// @param[in] view Camera, viewport and Hi-Z of the view.
/// @param[in] flags Enabled cluster tests of the view.
/// @param[in] maxPixelsPerEdge Projected geometric error, in pixels, a selected cluster may show.
/// @param[in] viewFlags `rendercore::kPackedViewFlag*` bits.
/// @return The packed view.
[[nodiscard]] GP_RENDERER_API rendercore::PackedView makeClusterDagPackedView(
    const CullingViewParams& view, ClusterCullFlags flags, Float32 maxPixelsPerEdge, UInt32 viewFlags
) noexcept;

}   // namespace gp::renderer
