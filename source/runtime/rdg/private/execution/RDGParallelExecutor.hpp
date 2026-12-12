// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandForward.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "memory/allocators/IAllocator.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::rdg
{

class RDGWorkerCommandPool;

/// @brief Contiguous run of live passes `[beginOrder, endOrder)` recorded into one deferred command list.
struct RDGRecordingBatch
{
    /// @brief First compiled order of the batch.
    gp::UInt32 beginOrder{ 0u };

    /// @brief One past the last compiled order of the batch.
    gp::UInt32 endOrder{ 0u };

    /// @brief Deferred list the batch was recorded into (`nullptr` until recorded).
    rhi::command::CommandList* cmdList{ nullptr };
};

/// @brief Splits the live passes into at most `targetBatchCount` contiguous batches of at least `minPassesPerBatch`.
/// @details A pass merged into its predecessor's render pass always stays in the predecessor's batch: a hardware
///          render pass cannot span two command lists.
/// @param[in] passes Pass table in declaration order.
/// @param[in] graph Compiled graph (`passOrder`, `livePassCount`).
/// @param[in] targetBatchCount Desired batch count (typically the job system's worker slot count).
/// @param[in] minPassesPerBatch Smallest batch worth a job (`r.RDG.MinPassesPerParallelBatch`).
/// @param[out] outBatches Receives the batches (capacity `graph.livePassCount`).
/// @return Number of batches written.
[[nodiscard]] GP_RDG_API gp::UInt32 partitionRecordingBatches(
    const RDGPassNode* passes,
    const RDGCompiledGraph& graph,
    gp::UInt32 targetBatchCount,
    gp::UInt32 minPassesPerBatch,
    RDGRecordingBatch* outBatches
) noexcept;

/// @brief Records the live passes `[beginOrder, endOrder)` into `cmdList`, with their split barrier halves.
/// @details For each pass: end the splits due before it, record its prologue, open/close its render pass (honoring
///          merges), run its execute callback through a resolver gated to that pass (`RDGResourceResolver::forPass`),
///          begin the splits due after it, destroy its payload. Touches only state
///          owned by the passes and splits of the range, so disjoint ranges may record concurrently.
/// @note Split transition pointers are left set; `releaseRecordedSplits()` clears them once every range is recorded.
GP_RDG_API void recordPassRange(
    rhi::command::CommandList& cmdList,
    RDGPassNode* passes,
    RDGCompiledGraph& graph,
    const RDGResourceResolver& resolver,
    const gp::thread::JobContext& jobContext,
    gp::UInt32 beginOrder,
    gp::UInt32 endOrder
) noexcept;

/// @brief Records the split begins due before the first pass (resources whose first use is on another queue).
GP_RDG_API void beginSplitsBeforeFirstPass(rhi::command::CommandList& cmdList, const RDGCompiledGraph& graph) noexcept;

/// @brief Records the split ends due before the epilogue.
GP_RDG_API void endSplitsBeforeEpilogue(rhi::command::CommandList& cmdList, const RDGCompiledGraph& graph) noexcept;

/// @brief Forgets every split transition after both halves were recorded (the command lists own them now).
GP_RDG_API void releaseRecordedSplits(RDGCompiledGraph& graph) noexcept;

/// @brief Records every live pass on `jobSystem` workers into pooled deferred lists and submits them in order.
/// @details Requires `r.RDG.ParallelExecute`, a job system, no serialized debug mode
/// (`isSerializedExecutionEnabled()`),
///          and at least two batches; otherwise records nothing and returns false so the caller records serially.
///          Each batch runs as one `parallelFor` item under
///          `ThreadRole::ParallelRender`; `parallelFor` returns once every batch is recorded (the calling thread helps
///          as worker slot 0). The lists are then submitted through `cmdList` in batch order, so the GPU sees
///          exactly the serial command stream.
/// @param[in,out] cmdList Immediate list whose pending commands precede the batches.
/// @param[in] jobSystem Job system to record on (`nullptr`: serial).
/// @param[in,out] workerPool Per-worker list pools (sized for `jobSystem`).
/// @param[in,out] passes Pass table.
/// @param[in,out] graph Compiled graph.
/// @param[in] resolver Handle resolver handed to pass callbacks.
/// @param[in,out] arena Frame arena backing the batch table.
/// @return True if the passes were recorded and submitted.
[[nodiscard]] GP_RDG_API bool recordPassesInParallel(
    rhi::command::CommandListImmediate& cmdList,
    gp::thread::JobSystem* jobSystem,
    RDGWorkerCommandPool& workerPool,
    RDGPassNode* passes,
    RDGCompiledGraph& graph,
    const RDGResourceResolver& resolver,
    gp::memory::IAllocator& arena
) noexcept;

}   // namespace gp::rdg
