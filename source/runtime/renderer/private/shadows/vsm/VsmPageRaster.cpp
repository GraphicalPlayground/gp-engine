// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file VsmPageRaster.cpp
/// @brief Dirty VSM page `PackedView` generation for multi-view VG traversal, HW/SW page raster, and per-page HZB.

#include "shadows/vsm/VsmPageRaster.hpp"
#include "culling/CullingViewParams.hpp"
#include "maths/base/Arithmetic.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Unpacks a column-major GPU `Float32[16]` matrix (`[col * 4 + row]`) into row-major `Matrix4x4F`.
/// @param[in] colMajor 16 floats in column-major order.
/// @return Equivalent row-major `Matrix4x4F`.
[[nodiscard]] math::Matrix4x4F fromGpuColumnMajor(const Float32 colMajor[16]) noexcept
{
    math::Matrix4x4F m{};
    m.m00 = colMajor[0];
    m.m10 = colMajor[1];
    m.m20 = colMajor[2];
    m.m30 = colMajor[3];
    m.m01 = colMajor[4];
    m.m11 = colMajor[5];
    m.m21 = colMajor[6];
    m.m31 = colMajor[7];
    m.m02 = colMajor[8];
    m.m12 = colMajor[9];
    m.m22 = colMajor[10];
    m.m32 = colMajor[11];
    m.m03 = colMajor[12];
    m.m13 = colMajor[13];
    m.m23 = colMajor[14];
    m.m33 = colMajor[15];
    return m;
}

}   // namespace

math::Matrix4x4F
    makeVsmPageViewProjection(const VsmProjectionData& vsmProj, const UInt32 pageX, const UInt32 pageY) noexcept
{
    const Float32 dim = static_cast<Float32>(kVsmPageTableDim);
    const Float32 px = static_cast<Float32>(gp::math::min(pageX, kVsmPageTableDim - 1u));
    const Float32 py = static_cast<Float32>(gp::math::min(pageY, kVsmPageTableDim - 1u));

    // Zoom virtual UV `[px/dim, (px+1)/dim] x [py/dim, (py+1)/dim]` into NDC `[-1, 1] x [-1, 1]`.
    const Float32 tx = dim - 1.0f - 2.0f * px;
    const Float32 ty = 2.0f * py + 1.0f - dim;
    const math::Matrix4x4F pageZoom =
        math::Matrix4x4F::translation(tx, ty, 0.0f) * math::Matrix4x4F::scale(dim, dim, 1.0f);
    return pageZoom * fromGpuColumnMajor(vsmProj.viewProj);
}

rendercore::PackedView makeVsmDirtyPagePackedView(
    const VsmProjectionData& vsmProj,
    const VsmDirtyPageRecord& dirtyPage,
    const Float32 maxPixelsPerEdge,
    const bool enableSwRaster,
    const UInt32 hzbIndex
) noexcept
{
    const math::Matrix4x4F pageVP = makeVsmPageViewProjection(vsmProj, dirtyPage.pageX, dirtyPage.pageY);
    CullingViewParams view{};
    view.viewProj = pageVP;
    view.hzbViewProj = pageVP;
    view.cameraPosition[0] = vsmProj.worldCenterExtent[0];
    view.cameraPosition[1] = vsmProj.worldCenterExtent[1];
    view.cameraPosition[2] = vsmProj.worldCenterExtent[2];
    view.tanHalfFov = 1.0f;
    view.viewportWidth = kVsmPageSize;
    view.viewportHeight = kVsmPageSize;
    view.hzbWidth = kVsmPageSize / 2u;
    view.hzbHeight = kVsmPageSize / 2u;
    view.hzbMipCount = kVsmPageHzbMipCount;

    ClusterCullFlags flags = ClusterCullFlags::Frustum | ClusterCullFlags::Subpixel;
    if (hzbIndex != rendercore::kPackedViewNoHzb)
    {
        flags = flags | ClusterCullFlags::HZB;
    }

    const UInt32 viewFlags = enableSwRaster ? rendercore::kPackedViewFlagSwRaster : 0u;
    rendercore::PackedView packed = makeClusterDagPackedView(view, flags, maxPixelsPerEdge, viewFlags);
    packed.hzbIndex = hzbIndex;
    return packed;
}

UInt32 buildVsmDirtyPagePackedViews(
    const gp::ConstVectorView<VsmProjectionData> projections,
    const gp::ConstVectorView<VsmDirtyPageRecord> dirtyPages,
    const Float32 maxPixelsPerEdge,
    const bool enableSwRaster,
    gp::Vector<rendercore::PackedView>& outViews
) noexcept
{
    outViews.clear();
    const UInt32 limit = gp::math::min(static_cast<UInt32>(dirtyPages.size()), kClusterDagMaxViews);
    outViews.reserve(limit);
    for (UInt32 i = 0u; i < limit; ++i)
    {
        const VsmDirtyPageRecord& rec = dirtyPages[i];
        if (rec.vsmId >= projections.size())
        {
            continue;
        }
        outViews.pushBack(makeVsmDirtyPagePackedView(projections[rec.vsmId], rec, maxPixelsPerEdge, enableSwRaster));
    }
    return static_cast<UInt32>(outViews.size());
}

}   // namespace gp::renderer
