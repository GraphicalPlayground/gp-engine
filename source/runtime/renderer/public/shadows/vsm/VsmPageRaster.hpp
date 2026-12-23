// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "scene/PackedView.hpp"
#include "shadows/vsm/VsmTypes.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Number of HZB mip levels generated per 128x128 physical shadow page (`64x64` down to `1x1`).
inline constexpr UInt32 kVsmPageHzbMipCount = 7u;

/// @brief `$Globals` uniform block for `VsmPageHzb.hlsl` (16 bytes).
struct VsmPageHzbParams
{
public:
    UInt32 physicalPageIndex{ 0u };   ///< Source physical page slot in `VSM.PhysicalPagePool`.
    UInt32 atlasPagesX{ 1u };         ///< Number of physical pages per row in `VSM.PhysicalPagePool`.
    UInt32 sliceIndex{ 0u };          ///< `Texture2DArray` slice (`0` = dynamic, `1` = static).
    UInt32 reserved{ 0u };
};

static_assert(sizeof(VsmPageHzbParams) == 16u);
static_assert(std::is_trivially_copyable_v<VsmPageHzbParams>);

/// @brief `$Globals` uniform block for `VsmPageRasterHw.hlsl` (80 bytes).
struct VsmHwRasterParams
{
public:
    Float32 pageViewProj[16]{};   ///< Column-major Reverse-Z page-zoomed view-projection (`[-1, 1]^2` = page).
    UInt32 pageParams[4]{};       ///< `x`: physicalPageIndex, `y`: atlasPagesX, `z`: sliceIndex, `w`: clusterIndex.
};

static_assert(sizeof(VsmHwRasterParams) == 80u);
static_assert(std::is_trivially_copyable_v<VsmHwRasterParams>);

/// @brief Builds the row-major Reverse-Z view-projection matrix zooming a single 128x128 virtual page `(pageX, pageY)`
///        of `vsmProj` into full `[-1, 1]^2` NDC space.
/// @details Allows frustum culling, HW rasterization (`128x128` viewport), SW rasterization, and per-page HZB
///          occlusion to operate on each dirty page as a standard `128x128` view.
/// @param[in] vsmProj Full 16K x 16K virtual shadow map projection.
/// @param[in] pageX Virtual page X coordinate `[0 .. kVsmPageTableDim - 1]`.
/// @param[in] pageY Virtual page Y coordinate `[0 .. kVsmPageTableDim - 1]`.
/// @return Row-major `Matrix4x4F` mapping world points inside `(pageX, pageY)` to NDC `[-1, 1]^2`.
[[nodiscard]] GP_RENDERER_API math::Matrix4x4F
    makeVsmPageViewProjection(const VsmProjectionData& vsmProj, UInt32 pageX, UInt32 pageY) noexcept;

/// @brief Same as `makeVsmPageViewProjection`, for a whole block of `kVsmPageBlockDim` x `kVsmPageBlockDim` pages.
/// @param[in] vsmProj Full virtual shadow map projection.
/// @param[in] pageX X coordinate of any page of the block.
/// @param[in] pageY Y coordinate of any page of the block.
/// @return Matrix mapping world points inside the block to NDC `[-1, 1]^2`.
[[nodiscard]] GP_RENDERER_API math::Matrix4x4F
    makeVsmPageBlockViewProjection(const VsmProjectionData& vsmProj, UInt32 pageX, UInt32 pageY) noexcept;

/// @brief Packs one dirty VSM page into a `rendercore::PackedView` for multi-view virtual geometry traversal (P3.1).
/// @param[in] vsmProj Owning virtual shadow map projection.
/// @param[in] dirtyPage Dirty page record (`vsmId`, `physicalPageIndex`, `pageX`, `pageY`).
/// @param[in] maxPixelsPerEdge Maximum projected cluster error in shadow texels.
/// @param[in] enableSwRaster True to allow small clusters to route to SW compute raster (`kPackedViewFlagSwRaster`).
/// @param[in] hzbIndex Per-page HZB index for shadow-view occlusion, or `kPackedViewNoHzb` to disable HZB culling.
/// @return Populated `rendercore::PackedView` with `128x128` viewport and page-zoomed frustum planes.
[[nodiscard]] GP_RENDERER_API rendercore::PackedView makeVsmDirtyPagePackedView(
    const VsmProjectionData& vsmProj,
    const VsmDirtyPageRecord& dirtyPage,
    Float32 maxPixelsPerEdge,
    bool enableSwRaster,
    UInt32 hzbIndex = rendercore::kPackedViewNoHzb
) noexcept;

/// @brief Packs a batch of dirty VSM pages into `rendercore::PackedView` records for multi-view VG traversal.
/// @param[in] projections Active virtual shadow map projection table indexed by `dirtyPage.vsmId`.
/// @param[in] dirtyPages Dirty page records scheduled for rasterization this frame.
/// @param[in] maxPixelsPerEdge Maximum projected cluster error in shadow texels.
/// @param[in] enableSwRaster True to enable hybrid HW + SW routing per dirty page view.
/// @param[out] outViews Receives up to `kClusterDagMaxViews` packed views (cleared before filling).
/// @return Number of dirty page views written to `outViews`.
[[nodiscard]] GP_RENDERER_API UInt32 buildVsmDirtyPagePackedViews(
    gp::ConstVectorView<VsmProjectionData> projections,
    gp::ConstVectorView<VsmDirtyPageRecord> dirtyPages,
    Float32 maxPixelsPerEdge,
    bool enableSwRaster,
    gp::Vector<rendercore::PackedView>& outViews
) noexcept;

}   // namespace gp::renderer
