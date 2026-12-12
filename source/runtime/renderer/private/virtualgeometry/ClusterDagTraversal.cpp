// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "scene/GpuMatrixPacking.hpp"

namespace gp::renderer
{

ClusterDagTraverseParams makeClusterDagTraverseParams(
    const CullingViewParams& view,
    const ClusterCullFlags flags,
    const Float32 maxPixelsPerEdge,
    const UInt32 maxQueueItems,
    const UInt32 dagInstanceCount,
    const UInt32 maxVisibleClusters,
    const CullPass pass
) noexcept
{
    ClusterDagTraverseParams params{};
    rendercore::toGpuColumnMajor(view.viewProj, params.viewProj);
    rendercore::toGpuColumnMajor(view.hzbViewProj, params.hzbViewProj);
    packFrustumPlanes(view.viewProj, params.frustumPlanes);
    params.cameraPosition[0] = view.cameraPosition[0];
    params.cameraPosition[1] = view.cameraPosition[1];
    params.cameraPosition[2] = view.cameraPosition[2];
    params.viewportSize[0] = static_cast<Float32>(view.viewportWidth);
    params.viewportSize[1] = static_cast<Float32>(view.viewportHeight);
    params.viewportSize[2] = static_cast<Float32>(view.hzbWidth);
    params.viewportSize[3] = static_cast<Float32>(view.hzbHeight);
    const bool hasProjection = (view.tanHalfFov > 1e-4f) && (view.viewportHeight > 0u);
    params.lodParams[0] = hasProjection ? (static_cast<Float32>(view.viewportHeight) / (2.0f * view.tanHalfFov))
                                        : kClusterDagFallbackProjScale;
    params.lodParams[1] =
        (maxPixelsPerEdge > kClusterDagMinPixelsPerEdge) ? maxPixelsPerEdge : kClusterDagMinPixelsPerEdge;
    params.queueLimits[0] = maxQueueItems;
    params.queueLimits[1] = dagInstanceCount;
    params.cullFlags[0] = static_cast<UInt32>(flags);
    params.cullFlags[1] = view.getHzbMaxMip();
    params.cullFlags[2] = maxVisibleClusters;
    params.cullFlags[3] = static_cast<UInt32>(pass);
    return params;
}

}   // namespace gp::renderer
