// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "Renderer.hpp"
#include "resources/GpuTlsfAllocator.hpp"
#include "transfer/GpuTlsfCopyLayouts.hpp"

namespace gp::renderer
{

/// @brief GPU-ready form of a `GpuTlsfMove` list: the op records, the dispatch shape and the copy mode.
struct GpuTlsfCopyPlan
{
    gp::Vector<rendercore::GpuTlsfCopyOpGpu> ops{};          ///< Records read by `GpuTlsfCopy.hlsl`.
    UInt32 mode{ rendercore::kGpuTlsfCopyModeSequential };   ///< `kGpuTlsfCopyMode*`.
    UInt32 groupCount{ 0u };                                 ///< Workgroups to dispatch (0: nothing to copy).
};

/// @brief Turns byte moves into the op records and dispatch shape of `GpuTlsfCopy.hlsl`.
/// @details When every destination ends at or below the lowest source (no move can clobber another's source), the
///          moves split into `<= 64 KiB` chunks copied by one workgroup each (`kGpuTlsfCopyModeParallel`). Otherwise
///          one workgroup replays the moves in order, syncing between the load and store of every step, which is
///          exact for the left-overlapping moves `GpuTlsfAllocator::compact()` emits (`kGpuTlsfCopyModeSequential`).
/// @param[in] moves Moves with 4-byte aligned offsets and sizes; destination ranges must not overlap each other.
/// @param[out] outPlan Receives the records (cleared first).
GP_RENDERER_API void buildGpuTlsfCopyPlan(gp::ConstVectorView<GpuTlsfMove> moves, GpuTlsfCopyPlan& outPlan) noexcept;

/// @brief Uploads `plan` and adds the `GpuTlsfCopy` compute pass moving ranges inside `buffer`.
/// @details Adds nothing when `plan.groupCount == 0`. The op upload is a copy pass declared just before the dispatch.
/// @note `plan` is read when the graph executes: it must stay alive and unchanged until `execute()` returns.
/// @param[in,out] builder Graph of the current frame.
/// @param[in] shader `GpuTlsfCopy.hlsl` shader and pipeline.
/// @param[in] buffer Buffer whose ranges move (bound as `RWStructuredBuffer<uint>`).
/// @param[in] bufferSizeInBytes Bytes of `buffer` the view covers (multiple of 4).
/// @param[in] plan Plan from `buildGpuTlsfCopyPlan()`.
GP_RENDERER_API void addGpuTlsfCopyPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGComputeShader& shader,
    gp::rdg::RDGBufferHandle buffer,
    UInt32 bufferSizeInBytes,
    const GpuTlsfCopyPlan& plan
) noexcept;

}   // namespace gp::renderer
