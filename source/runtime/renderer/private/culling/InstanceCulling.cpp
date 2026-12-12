// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/InstanceCulling.hpp"
#include "scene/GpuMatrixPacking.hpp"

namespace gp::renderer
{

InstanceCullGlobals makeInstanceCullGlobals(
    const CullingViewParams& view,
    const UInt32 drawCount,
    const bool enableFrustum,
    const bool enableHzb,
    const UInt32 indirectViewStride,
    const CullPass pass
) noexcept
{
    InstanceCullGlobals globals{};
    rendercore::toGpuColumnMajor(view.hzbViewProj, globals.hzbViewProj);
    if (pass == CullPass::Pass1)
    {
        packFrustumPlanes(view.viewProj, globals.frustumPlanes);
    }
    globals.cullParams[0] = static_cast<Float32>(drawCount);
    globals.cullParams[1] = enableFrustum ? 1.0f : 0.0f;
    globals.cullParams[2] = enableHzb ? 1.0f : 0.0f;
    globals.cullParams[3] = static_cast<Float32>(view.getHzbMaxMip());
    globals.hzbSize[0] = static_cast<Float32>(view.hzbWidth);
    globals.hzbSize[1] = static_cast<Float32>(view.hzbHeight);
    globals.hzbSize[2] = static_cast<Float32>(indirectViewStride);
    globals.hzbSize[3] = static_cast<Float32>(pass);
    return globals;
}

}   // namespace gp::renderer
