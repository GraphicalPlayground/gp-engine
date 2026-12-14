// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterCulling.hpp"
#include "scene/GpuMatrixPacking.hpp"

namespace gp::renderer
{

ClusterCullParams makeClusterCullGlobals(
    const CullingViewParams& view, const ClusterCullFlags flags, const UInt32 maxVisibleClusters, const CullPass pass
) noexcept
{
    ClusterCullParams globals{};
    rendercore::toGpuColumnMajor(view.viewProj, globals.viewProj);
    rendercore::toGpuColumnMajor(view.hzbViewProj, globals.hzbViewProj);
    packFrustumPlanes(view.viewProj, globals.frustumPlanes);
    globals.cameraPosition[0] = view.cameraPosition[0];
    globals.cameraPosition[1] = view.cameraPosition[1];
    globals.cameraPosition[2] = view.cameraPosition[2];
    globals.viewportSize[0] = static_cast<Float32>(view.viewportWidth);
    globals.viewportSize[1] = static_cast<Float32>(view.viewportHeight);
    globals.viewportSize[2] = static_cast<Float32>(view.hzbWidth);
    globals.viewportSize[3] = static_cast<Float32>(view.hzbHeight);
    globals.cullFlags[0] = static_cast<UInt32>(flags);
    globals.cullFlags[1] = view.getHzbMaxMip();
    globals.cullFlags[2] = maxVisibleClusters;
    globals.cullFlags[3] = static_cast<UInt32>(pass);
    return globals;
}

}   // namespace gp::renderer
