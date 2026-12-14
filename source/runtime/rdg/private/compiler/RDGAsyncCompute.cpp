// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "compiler/RDGAsyncCompute.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "device/RHIGlobals.hpp"
#include "sync/SyncEnums.hpp"
#include "validation/RDGDebugModes.hpp"

namespace gp::rdg
{

namespace
{

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGAsyncCompute(
    "r.RDG.AsyncCompute",
    1,
    "0: run every RDG pass on the graphics queue; 1: run passes flagged AsyncCompute on the async compute queue when " "the RHI supports it.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

}   // namespace

bool isAsyncComputeEnabled() noexcept
{
    return rhi::getRHIGlobals().supportsAsyncCompute && g_cvarRDGAsyncCompute.getValueOnAnyThread() != 0 &&
           !isSerializedExecutionEnabled();
}

rhi::sync::PipelineStage resolvePassPipeline(const RDGPassFlags flags, const bool isAsyncEnabled) noexcept
{
    const bool isAsync = (flags & RDGPassFlags::AsyncCompute) != RDGPassFlags::None;
    const bool isRaster = (flags & RDGPassFlags::Raster) != RDGPassFlags::None;
    return (isAsyncEnabled && isAsync && !isRaster) ? rhi::sync::PipelineStage::AsyncCompute
                                                    : rhi::sync::PipelineStage::Graphics;
}

}   // namespace gp::rdg
