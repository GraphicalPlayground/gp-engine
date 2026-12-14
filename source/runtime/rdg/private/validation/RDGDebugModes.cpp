// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "validation/RDGDebugModes.hpp"
#include "console/AutoConsoleVariable.hpp"

namespace gp::rdg
{

namespace
{

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGImmediateMode(
    "r.RDG.ImmediateMode",
    0,
    "0: normal RDG scheduling; 1: record every pass serially on the graphics queue, without render-pass merging, " "split barriers, or transient aliasing, to bisect corruption to one pass.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGDebugFlushGPU(
    "r.RDG.Debug.FlushGPU",
    0,
    "0: submit the RDG frame as a whole; 1: submit and wait for the GPU after every pass (implies serial recording).",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

}   // namespace

bool isImmediateModeEnabled() noexcept
{
    return g_cvarRDGImmediateMode.getValueOnAnyThread() != 0;
}

bool isDebugFlushGpuEnabled() noexcept
{
    return g_cvarRDGDebugFlushGPU.getValueOnAnyThread() != 0;
}

bool isSerializedExecutionEnabled() noexcept
{
    return isImmediateModeEnabled() || isDebugFlushGpuEnabled();
}

}   // namespace gp::rdg
