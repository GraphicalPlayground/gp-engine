// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"

namespace gp::rdg
{

/// @brief Checks whether `r.RDG.ImmediateMode` asks for a fully serialized, unaliased graph.
/// @details Immediate mode trades every overlap the graph normally buys for a frame that is easy to bisect: passes
///          record one after another on the calling thread, on the graphics queue, each in its own render pass, with
///          whole barriers and committed (never aliased) transients. A corruption that disappears here comes from one
///          of those overlaps; one that remains belongs to a single pass.
/// @note Execute callbacks still run inside `RDGBuilder::execute()`, after the whole graph compiled, not at
///       `addPass()`: compile culls and solves barriers over the whole graph, so it cannot run pass by pass.
/// @return True if the CVar is non-zero.
[[nodiscard]] GP_RDG_API bool isImmediateModeEnabled() noexcept;

/// @brief Checks whether `r.RDG.Debug.FlushGPU` asks execution to wait for the GPU after every pass.
/// @details Each pass is submitted and waited on before the next one records, so a device loss or a GPU crash dump
///          stops at the pass that caused it instead of somewhere later in the frame.
/// @return True if the CVar is non-zero.
[[nodiscard]] GP_RDG_API bool isDebugFlushGpuEnabled() noexcept;

/// @brief Checks whether either debug mode needs the graph recorded serially.
/// @details Both modes require one queue, one recording thread, no render pass spanning two passes, and no split
///          barrier spanning a pass boundary: a GPU wait cannot sit inside a render pass or between the halves of a
///          split barrier. Parallel recording, async compute, render-pass merging, and same-queue split barriers all
///          consult this one predicate.
/// @return `isImmediateModeEnabled() || isDebugFlushGpuEnabled()`.
[[nodiscard]] GP_RDG_API bool isSerializedExecutionEnabled() noexcept;

}   // namespace gp::rdg
