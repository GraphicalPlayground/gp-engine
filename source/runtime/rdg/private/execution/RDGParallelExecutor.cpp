// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "execution/RDGParallelExecutor.hpp"
#include "builder/RDGPass.hpp"
#include "commands/CommandListImmediate.hpp"
#include "compiler/RDGCompiler.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "containers/strings/CharTraits.hpp"
#include "debug/RDGEventScope.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "diagnostics/Breadcrumbs.hpp"
#include "execution/RDGWorkerCommandPool.hpp"
#include "profiling/Profiler.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "sync/Transition.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/roles/ScopedThreadRole.hpp"
#include "threading/roles/ThreadRoleEnums.hpp"
#include "validation/RDGDebugModes.hpp"

namespace gp::rdg
{

namespace
{

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGParallelExecute(
    "r.RDG.ParallelExecute",
    1,
    "0: record every RDG pass on the calling thread; 1: record batches of passes on job-system workers into deferred " "command lists, submitted in compiled order.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGMinPassesPerParallelBatch(
    "r.RDG.MinPassesPerParallelBatch",
    8,
    "Smallest number of passes recorded as one parallel batch; graphs with fewer than twice this many record serially.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

/// @brief Returns the first split (sorted by end order) that ends at or after `order`.
[[nodiscard]] gp::UInt32 findFirstSplitEnd(const RDGCompiledGraph& graph, const gp::UInt32 order) noexcept
{
    gp::UInt32 index = 0u;
    while (index < graph.splitTransitionCount && graph.splitTransitions[index].endBeforeOrder < order)
    {
        ++index;
    }
    return index;
}

/// @brief Returns the first `splitBeginOrder` slot whose split begins after pass `order` or later.
/// @note Splits beginning before the first pass (`kInvalidPassOrder`) sort first and are skipped.
[[nodiscard]] gp::UInt32 findFirstSplitBegin(const RDGCompiledGraph& graph, const gp::UInt32 order) noexcept
{
    gp::UInt32 index = 0u;
    while (index < graph.splitTransitionCount)
    {
        const gp::UInt32 beginAfter = graph.splitTransitions[graph.splitBeginOrder[index]].beginAfterOrder;
        if (beginAfter != kInvalidPassOrder && beginAfter >= order)
        {
            break;
        }
        ++index;
    }
    return index;
}

/// @brief Records a compiled single-queue transition; the command list frees it once it executes.
void recordTransition(rhi::command::CommandList& cmdList, rhi::sync::Transition*& transition) noexcept
{
    if (transition == nullptr)
    {
        return;
    }
    cmdList.beginTransition(transition);
    cmdList.endTransition(transition);
    transition = nullptr;
}

/// @brief Shared state of the `parallelFor` recording jobs; each item writes only its own batch.
struct ParallelRecordContext
{
    RDGRecordingBatch* batches{ nullptr };
    RDGWorkerCommandPool* workerPool{ nullptr };
    RDGPassNode* passes{ nullptr };
    RDGCompiledGraph* graph{ nullptr };
    const RDGResourceResolver* resolver{ nullptr };
};

void recordBatches(
    const gp::UInt32 startIndex, const gp::UInt32 count, void* const userData, const gp::thread::JobContext& context
) noexcept
{
    const gp::thread::ScopedThreadRole parallelRender(gp::thread::ThreadRole::ParallelRender);
    ParallelRecordContext& ctx = *static_cast<ParallelRecordContext*>(userData);
    for (gp::UInt32 i = startIndex; i < startIndex + count; ++i)
    {
        RDGRecordingBatch& batch = ctx.batches[i];
        rhi::command::CommandList& cmdList = ctx.workerPool->acquire(context);
        recordPassRange(cmdList, ctx.passes, *ctx.graph, *ctx.resolver, context, batch.beginOrder, batch.endOrder);
        cmdList.finishRecording();
        batch.cmdList = &cmdList;
    }
}

}   // namespace

gp::UInt32 partitionRecordingBatches(
    const RDGPassNode* const passes,
    const RDGCompiledGraph& graph,
    const gp::UInt32 targetBatchCount,
    const gp::UInt32 minPassesPerBatch,
    RDGRecordingBatch* const outBatches
) noexcept
{
    const gp::UInt32 live = graph.livePassCount;
    const gp::UInt32 batchTarget = (targetBatchCount == 0u) ? 1u : targetBatchCount;
    const gp::UInt32 evenSize = (live + batchTarget - 1u) / batchTarget;
    const gp::UInt32 batchSize =
        (evenSize > minPassesPerBatch) ? evenSize : (minPassesPerBatch == 0u ? 1u : minPassesPerBatch);

    gp::UInt32 batchCount = 0u;
    for (gp::UInt32 order = 0u; order < live;)
    {
        gp::UInt32 end = (live - order > batchSize) ? order + batchSize : live;
        while (end < live && passes[graph.passOrder[end]].isMergedWithPrevious)
        {
            ++end;
        }
        outBatches[batchCount++] = RDGRecordingBatch{ .beginOrder = order, .endOrder = end };
        order = end;
    }
    return batchCount;
}

void recordPassRange(
    rhi::command::CommandList& cmdList,
    RDGPassNode* const passes,
    RDGCompiledGraph& graph,
    const RDGResourceResolver& resolver,
    const gp::thread::JobContext& jobContext,
    const gp::UInt32 beginOrder,
    const gp::UInt32 endOrder
) noexcept
{
    const RDGSplitTransition* const splits = graph.splitTransitions;
    rhi::sync::RenderQuery* const* const timestamps = graph.passTimestampQueries;
    gp::UInt32 nextSplitEnd = findFirstSplitEnd(graph, beginOrder);
    gp::UInt32 nextSplitBegin = findFirstSplitBegin(graph, beginOrder);

    for (gp::UInt32 orderIndex = beginOrder; orderIndex < endOrder; ++orderIndex)
    {
        // Each half is recorded on its own queue: a queue crossing signals on the producer's queue (fork) and waits
        // on the consumer's (join).
        for (; nextSplitEnd < graph.splitTransitionCount && splits[nextSplitEnd].endBeforeOrder == orderIndex;
             ++nextSplitEnd)
        {
            const rhi::command::CommandListScopedPipeline scope(cmdList, splits[nextSplitEnd].dstPipeline);
            cmdList.endTransition(splits[nextSplitEnd].transition);
        }

        RDGPassNode& pass = passes[graph.passOrder[orderIndex]];
        const RDGResourceResolver passResolver = resolver.forPass(pass);
        const RDGPassExecutionContext execContext{ .cmdList = cmdList,
                                                   .resources = passResolver,
                                                   .jobContext = jobContext };
        {
            const rhi::command::CommandListScopedPipeline passScope(cmdList, pass.pipeline);
            recordTransition(cmdList, pass.prologueTransition);
            pass.prologueTransitionInfos = {};

            const bool opensRenderPass = (pass.flags & RDGPassFlags::Raster) != RDGPassFlags::None &&
                                         (pass.flags & RDGPassFlags::SkipRenderPass) == RDGPassFlags::None;
            const bool isNextMerged =
                orderIndex + 1u < graph.livePassCount && passes[graph.passOrder[orderIndex + 1u]].isMergedWithPrevious;
            if (opensRenderPass && !pass.isMergedWithPrevious)
            {
                cmdList.beginRenderPass(pass.renderPassInfo, pass.name.baseCString());
            }
            {
                // CPU zone for the recording cost; the breadcrumb marks the GPU work (crash dumps and GPUProfiler).
                GP_PROFILE_SCOPE_N("RDG::Pass");
                GP_PROFILE_ZONE_TEXT(pass.name.baseCString(), gp::CharTraits<char>::length(pass.name.baseCString()));
                // The breadcrumb carries the scope path (`Culling/ClusterDag/Pass1/ClusterDagTraverse0`) so a GPU
                // crash report names the scope as well as the pass.
                [[maybe_unused]] const RDGEventScope* const eventScope =
                    (pass.eventScope < graph.eventScopeCount) ? &graph.eventScopes[pass.eventScope] : nullptr;
                [[maybe_unused]] const gp::StringView scopePath =
                    (eventScope != nullptr) ? eventScope->path.view() : gp::StringView{};
                [[maybe_unused]] const gp::StringView scopeSeparator =
                    (eventScope != nullptr) ? gp::StringView("/") : gp::StringView{};
                GP_RHI_BREADCRUMB_EVENT_F(cmdList, "RDGPass", "{}{}{}", scopePath, scopeSeparator, pass.name);
                if (timestamps != nullptr)
                {
                    cmdList.endRenderQuery(timestamps[2u * orderIndex]);
                }
                pass.executeFn(execContext, pass.payload);
                if (timestamps != nullptr)
                {
                    cmdList.endRenderQuery(timestamps[2u * orderIndex + 1u]);
                }
            }
            if (opensRenderPass && !isNextMerged)
            {
                cmdList.endRenderPass();
            }
        }

        for (; nextSplitBegin < graph.splitTransitionCount &&
               splits[graph.splitBeginOrder[nextSplitBegin]].beginAfterOrder == orderIndex;
             ++nextSplitBegin)
        {
            const RDGSplitTransition& split = splits[graph.splitBeginOrder[nextSplitBegin]];
            const rhi::command::CommandListScopedPipeline scope(cmdList, split.srcPipeline);
            cmdList.beginTransition(split.transition);
        }

        if (pass.destroyPayloadFn != nullptr)
        {
            pass.destroyPayloadFn(pass.payload);
            pass.destroyPayloadFn = nullptr;
        }
    }
}

void beginSplitsBeforeFirstPass(rhi::command::CommandList& cmdList, const RDGCompiledGraph& graph) noexcept
{
    for (gp::UInt32 index = 0u; index < graph.splitTransitionCount; ++index)
    {
        const RDGSplitTransition& split = graph.splitTransitions[graph.splitBeginOrder[index]];
        if (split.beginAfterOrder != kInvalidPassOrder)
        {
            break;
        }
        const rhi::command::CommandListScopedPipeline scope(cmdList, split.srcPipeline);
        cmdList.beginTransition(split.transition);
    }
}

void endSplitsBeforeEpilogue(rhi::command::CommandList& cmdList, const RDGCompiledGraph& graph) noexcept
{
    for (gp::UInt32 index = findFirstSplitEnd(graph, graph.livePassCount); index < graph.splitTransitionCount; ++index)
    {
        const RDGSplitTransition& split = graph.splitTransitions[index];
        const rhi::command::CommandListScopedPipeline scope(cmdList, split.dstPipeline);
        cmdList.endTransition(split.transition);
    }
}

void releaseRecordedSplits(RDGCompiledGraph& graph) noexcept
{
    // Both halves are recorded, so the command lists own every split; clearing stops `endGraph()` retiring them.
    for (gp::UInt32 index = 0u; index < graph.splitTransitionCount; ++index)
    {
        graph.splitTransitions[index].transition = nullptr;
    }
}

bool recordPassesInParallel(
    rhi::command::CommandListImmediate& cmdList,
    gp::thread::JobSystem* const jobSystem,
    RDGWorkerCommandPool& workerPool,
    RDGPassNode* const passes,
    RDGCompiledGraph& graph,
    const RDGResourceResolver& resolver,
    gp::memory::IAllocator& arena
) noexcept
{
    if (jobSystem == nullptr || g_cvarRDGParallelExecute.getValueOnAnyThread() == 0 || isSerializedExecutionEnabled())
    {
        return false;
    }

    RDGRecordingBatch* batches = nullptr;
    if (!allocateArray(arena, graph.livePassCount, batches))
    {
        return false;
    }
    const gp::Int32 minPasses = g_cvarRDGMinPassesPerParallelBatch.getValueOnAnyThread();
    const gp::UInt32 batchCount = partitionRecordingBatches(
        passes,
        graph,
        jobSystem->getTotalWorkerSlotCount(),
        (minPasses > 0) ? static_cast<gp::UInt32>(minPasses) : 1u,
        batches
    );
    rhi::command::CommandListBase** lists = nullptr;
    if (batchCount < 2u || !allocateArray(arena, batchCount, lists))
    {
        return false;
    }

    ParallelRecordContext context{
        .batches = batches, .workerPool = &workerPool, .passes = passes, .graph = &graph, .resolver = &resolver
    };
    const gp::thread::JobSystemResult result = jobSystem->parallelFor(batchCount, 1u, &recordBatches, &context);
    if (result == gp::thread::JobSystemResult::NotInitialized)
    {
        // Rejected before any batch ran: recording serially instead is still exact.
        return false;
    }
    GP_CHECKF(result == gp::thread::JobSystemResult::Success, "RDG parallel recording failed after dispatch.");

    for (gp::UInt32 i = 0u; i < batchCount; ++i)
    {
        lists[i] = batches[i].cmdList;
    }
    cmdList.queueAsyncCommandListSubmit(gp::ConstVectorView<rhi::command::CommandListBase*>(lists, batchCount));
    return true;
}

}   // namespace gp::rdg
