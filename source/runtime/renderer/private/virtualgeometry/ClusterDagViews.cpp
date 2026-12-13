// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagViews.hpp"
#include "scene/GpuMatrixPacking.hpp"

namespace gp::renderer
{

rendercore::PackedView makeClusterDagPackedView(
    const CullingViewParams& view, const ClusterCullFlags flags, const Float32 maxPixelsPerEdge, const UInt32 viewFlags
) noexcept
{
    rendercore::PackedView packed{};
    rendercore::toGpuColumnMajor(view.viewProj, packed.viewProj);
    rendercore::toGpuColumnMajor(view.hzbViewProj, packed.hzbViewProj);
    packFrustumPlanes(view.viewProj, packed.frustumPlanes);
    packed.cameraPosition[0] = view.cameraPosition[0];
    packed.cameraPosition[1] = view.cameraPosition[1];
    packed.cameraPosition[2] = view.cameraPosition[2];
    packed.viewportSize[0] = static_cast<Float32>(view.viewportWidth);
    packed.viewportSize[1] = static_cast<Float32>(view.viewportHeight);
    packed.viewportSize[2] = static_cast<Float32>(view.hzbWidth);
    packed.viewportSize[3] = static_cast<Float32>(view.hzbHeight);
    const bool hasProjection = (view.tanHalfFov > 1e-4f) && (view.viewportHeight > 0u);
    packed.lodParams[0] = hasProjection ? (static_cast<Float32>(view.viewportHeight) / (2.0f * view.tanHalfFov))
                                        : kClusterDagFallbackProjScale;
    packed.lodParams[1] =
        (maxPixelsPerEdge > kClusterDagMinPixelsPerEdge) ? maxPixelsPerEdge : kClusterDagMinPixelsPerEdge;
    packed.cullFlags = static_cast<UInt32>(flags);
    packed.viewFlags = viewFlags;
    packed.hzbIndex = ((flags & ClusterCullFlags::HZB) != ClusterCullFlags::None) ? 0u : rendercore::kPackedViewNoHzb;
    packed.hzbMaxMip = view.getHzbMaxMip();
    return packed;
}

}   // namespace gp::renderer
