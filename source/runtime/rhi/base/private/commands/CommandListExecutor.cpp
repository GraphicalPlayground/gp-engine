// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListBase.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DeviceTypes.hpp"
#include "device/DynamicRHI.hpp"
#include "platforms/base/system/Futex.hpp"
#include "platforms/base/system/Thread.hpp"
#include "threading/Atomic.hpp"
#include "threading/roles/ThreadRole.hpp"
#include "threading/roles/ThreadRoleEnums.hpp"
#include <utility>

namespace gp::rhi::command
{

namespace
{

/// @brief Per thread: the batch list the RHI thread is replaying, returned by `getImmediateCommandList()` there.
thread_local CommandListImmediate* g_replayingList = nullptr;

void appendUniqueContext(gp::Vector<IComputeContext*>& outContexts, IComputeContext* const ctx) noexcept
{
    if (ctx == nullptr)
    {
        return;
    }
    for (IComputeContext* const existing: outContexts)
    {
        if (existing == ctx)
        {
            return;
        }
    }
    outContexts.emplaceBack(ctx);
}

}   // namespace

/// @brief One dispatched `submit()`: the packets moved out of the immediate list plus what the RHI thread needs to
///        finish it exactly as an inline `submit()` would.
struct RHIThreadBatch
{
    /// @brief Replay target owning the moved packets; an immediate list so lambdas get `CommandListImmediate&`.
    CommandListImmediate commands{};

    /// @brief Deferred command lists replayed after `commands`.
    gp::Vector<CommandListBase*> additionalLists{};

    /// @brief Resources released before the dispatch; deleting only these keeps resources the render thread drops
    ///        later, while later packets may still reference them, alive until their own batch.
    gp::Vector<resource::Resource*> resourcesToDelete{};

    /// @brief Frame metadata latched on the render thread when `flags` has `SubmitFlags::EndFrame`.
    EndFrameArgs endFrameArgs{};

    /// @brief Flags of the dispatched `submit()`.
    SubmitFlags flags{ SubmitFlags::None };
};

struct CommandListExecutor::RHIThreadState
{
    /// @brief Batch ring; slot `i % kMaxQueuedBatches` holds dispatch `i`.
    RHIThreadBatch batches[kMaxQueuedBatches]{};

    /// @brief Batches dispatched; written by the render thread only.
    gp::thread::Atomic<gp::UInt32> dispatchedBatchCount{ 0u };

    /// @brief Batches replayed; written by the RHI thread only, waited on by the render thread.
    gp::thread::Atomic<gp::UInt32> retiredBatchCount{ 0u };

    /// @brief Bumped on every dispatch and on stop; the RHI thread parks on it, so no wake-up is ever missed.
    gp::thread::Atomic<gp::UInt32> wakeGeneration{ 0u };

    /// @brief Non-zero once `stopRHIThread()` asked the thread to exit.
    gp::thread::Atomic<gp::UInt32> isStopRequested{ 0u };

    /// @brief Dispatch count right after the last `SubmitFlags::EndFrame` batch; render thread only.
    gp::UInt32 lastFrameEndBatch{ 0u };

    /// @brief The RHI OS thread.
    gp::platform::Thread thread{};
};

CommandListExecutor::CommandListExecutor() noexcept = default;

CommandListExecutor::~CommandListExecutor() noexcept
{
    stopRHIThread();
}

CommandListImmediate& CommandListExecutor::getImmediateCommandList() noexcept
{
    return (g_replayingList != nullptr) ? *g_replayingList : m_commandListImmediate;
}

bool CommandListExecutor::startRHIThread() noexcept
{
    if (isRHIThreadRunning())
    {
        return true;
    }
    if (m_bypass)
    {
        return false;
    }

    m_rhiThread = gp::makeUnique<RHIThreadState>();
    gp::platform::ThreadDesc desc{};
    desc.name = "GP_RHIThread";
    desc.entry = &CommandListExecutor::rhiThreadMain;
    desc.userData = this;
    if (m_rhiThread->thread.start(desc) != gp::platform::ThreadResult::Success)
    {
        m_rhiThread.reset();
        return false;
    }
    return true;
}

void CommandListExecutor::stopRHIThread() noexcept
{
    if (!isRHIThreadRunning())
    {
        return;
    }

    // Packets still in the immediate list replay inline later, after every batch dispatched before them.
    waitForRHIThread();
    m_rhiThread->isStopRequested.store(1u, gp::memory::MemoryOrder::Release);
    static_cast<void>(m_rhiThread->wakeGeneration.fetchAdd(1u, gp::memory::MemoryOrder::Release));
    gp::platform::Futex::wakeAll(m_rhiThread->wakeGeneration);
    static_cast<void>(m_rhiThread->thread.join());
    m_rhiThread.reset();
}

void CommandListExecutor::waitForRHIThread() noexcept
{
    if (isRHIThreadRunning())
    {
        waitForRetiredBatches(m_rhiThread->dispatchedBatchCount.load(gp::memory::MemoryOrder::Relaxed));
    }
}

void CommandListExecutor::waitForRetiredBatches(const gp::UInt32 target) noexcept
{
    for (;;)
    {
        const gp::UInt32 retired = m_rhiThread->retiredBatchCount.load(gp::memory::MemoryOrder::Acquire);
        if (static_cast<gp::Int32>(retired - target) >= 0)
        {
            return;
        }
        static_cast<void>(gp::platform::Futex::waitOnAddress(m_rhiThread->retiredBatchCount, retired));
    }
}

void CommandListExecutor::dispatchToRHIThread(
    const gp::ConstVectorView<CommandListBase*> additionalCommandLists, const SubmitFlags submitFlags
) noexcept
{
    RHIThreadState& state = *m_rhiThread;
    const gp::UInt32 index = state.dispatchedBatchCount.load(gp::memory::MemoryOrder::Relaxed);
    // The slot is free once the batch dispatched `kMaxQueuedBatches` earlier has retired.
    waitForRetiredBatches(index + 1u - kMaxQueuedBatches);

    RHIThreadBatch& batch = state.batches[index % kMaxQueuedBatches];
    m_commandListImmediate.moveRecordingTo(batch.commands);
    batch.additionalLists.clear();
    for (CommandListBase* const cmdList: additionalCommandLists)
    {
        batch.additionalLists.pushBack(cmdList);
    }
    batch.flags = submitFlags;
    batch.resourcesToDelete.clear();
    if ((submitFlags & SubmitFlags::DeleteResources) != SubmitFlags::None)
    {
        resource::ResourceDeletionQueue::gatherResourcesToDelete(
            batch.resourcesToDelete, resource::ResourceDeletionQueue::shouldIncludeExtendedLifetimeResources()
        );
    }
    DynamicRHI* const rhi = getDynamicRHI();
    if ((submitFlags & SubmitFlags::EndFrame) != SubmitFlags::None && rhi != nullptr)
    {
        batch.endFrameArgs = rhi->latchEndFrameArgs();
    }

    state.dispatchedBatchCount.store(index + 1u, gp::memory::MemoryOrder::Release);
    static_cast<void>(state.wakeGeneration.fetchAdd(1u, gp::memory::MemoryOrder::Release));
    gp::platform::Futex::wakeOne(state.wakeGeneration);

    if ((submitFlags & SubmitFlags::FlushRHIThread) != SubmitFlags::None)
    {
        waitForRetiredBatches(index + 1u);
    }
    if ((submitFlags & SubmitFlags::EndFrame) != SubmitFlags::None)
    {
        // Frame N may record only once frame N - 1 is translated: one frame of latency, no more.
        waitForRetiredBatches(state.lastFrameEndBatch);
        state.lastFrameEndBatch = index + 1u;
    }
}

gp::UInt32 CommandListExecutor::rhiThreadMain(void* const userData) noexcept
{
    CommandListExecutor& executor = *static_cast<CommandListExecutor*>(userData);
    RHIThreadState& state = *executor.m_rhiThread;
    const bool ownsRole =
        thread::ThreadRoleRegistry::attachCurrentThread(thread::NamedThread::RHI) == thread::ThreadRoleResult::Success;

    gp::UInt32 retired = state.retiredBatchCount.load(gp::memory::MemoryOrder::Relaxed);
    for (;;)
    {
        // Read the generation before the checks: a dispatch or stop after them changes it, and the wait returns.
        const gp::UInt32 generation = state.wakeGeneration.load(gp::memory::MemoryOrder::Acquire);
        if (state.dispatchedBatchCount.load(gp::memory::MemoryOrder::Acquire) != retired)
        {
            RHIThreadBatch& batch = state.batches[retired % kMaxQueuedBatches];
            const bool hasEndFrame = (batch.flags & SubmitFlags::EndFrame) != SubmitFlags::None;
            g_replayingList = &batch.commands;
            executor.submitInternal(
                batch.commands,
                gp::ConstVectorView<CommandListBase*>(batch.additionalLists.data(), batch.additionalLists.size()),
                batch.flags,
                &batch.resourcesToDelete,
                hasEndFrame ? &batch.endFrameArgs : nullptr
            );
            // Commands enqueued by end-of-frame work land in the batch list; replay them before the slot is reused.
            if (batch.commands.hasCommands())
            {
                executor.submitInternal(batch.commands, {}, SubmitFlags::SubmitToGPU, nullptr, nullptr);
            }
            g_replayingList = nullptr;

            ++retired;
            state.retiredBatchCount.store(retired, gp::memory::MemoryOrder::Release);
            gp::platform::Futex::wakeAll(state.retiredBatchCount);
            continue;
        }
        if (state.isStopRequested.load(gp::memory::MemoryOrder::Acquire) != 0u)
        {
            break;
        }
        static_cast<void>(gp::platform::Futex::waitOnAddress(state.wakeGeneration, generation));
    }

    if (ownsRole)
    {
        static_cast<void>(thread::ThreadRoleRegistry::detachCurrentThread(thread::NamedThread::RHI));
    }
    return 0u;
}

void CommandListExecutor::latchBypass() noexcept
{
    if (m_bypass == m_bypassRequested)
    {
        return;
    }

    if (m_commandListImmediate.hasCommands())
    {
        submit({}, SubmitFlags::SubmitToGPU);
    }
    // Bypass replays on the calling thread: nothing may still be in flight on the RHI thread.
    waitForRHIThread();
    m_bypass = m_bypassRequested;
}

void CommandListExecutor::setBypass(const bool enableBypass) noexcept
{
    m_bypassRequested = enableBypass;
    latchBypass();
}

void CommandListExecutor::executeList(CommandListBase& cmdList) noexcept
{
    cmdList.execute();
    ++m_executedListCount;
}

void CommandListExecutor::submit(
    const gp::ConstVectorView<CommandListBase*> additionalCommandLists, const SubmitFlags submitFlags
) noexcept
{
    GP_CHECKF(g_replayingList == nullptr, "submit() called from a command the RHI thread is replaying.");
#if GP_WITH_RHI_BREADCRUMBS
    // Parent deferred lists' breadcrumb sub-trees on the recording side, before the packets leave the immediate list.
    for (CommandListBase* const cmdList: additionalCommandLists)
    {
        if (cmdList != nullptr && cmdList->hasCommands() && cmdList->m_breadcrumbAllocator.isValid() &&
            cmdList->m_unattachedSubTreeRoots.first != nullptr)
        {
            m_commandListImmediate.attachBreadcrumbSubTree(
                *cmdList->m_breadcrumbAllocator, cmdList->m_unattachedSubTreeRoots
            );
        }
    }
#endif

    if (isRHIThreadRunning() && !m_bypass)
    {
        dispatchToRHIThread(additionalCommandLists, submitFlags);
    }
    else
    {
        submitInternal(m_commandListImmediate, additionalCommandLists, submitFlags, nullptr, nullptr);
    }

    if ((submitFlags & SubmitFlags::EnableBypass) != SubmitFlags::None)
    {
        waitForRHIThread();
        m_bypassRequested = true;
        m_bypass = true;
    }
    else if ((submitFlags & SubmitFlags::DisableBypass) != SubmitFlags::None)
    {
        m_bypassRequested = false;
        m_bypass = false;
    }

    ++m_submitCount;
}

void CommandListExecutor::submitInternal(
    CommandListBase& primary,
    const gp::ConstVectorView<CommandListBase*> additionalCommandLists,
    const SubmitFlags submitFlags,
    gp::Vector<resource::Resource*>* const resourcesToDelete,
    const EndFrameArgs* const endFrameArgs
) noexcept
{
    FinalizeContextsArgs finalizeArgs{};
    bool executedImmediate = false;
#if GP_WITH_RHI_BREADCRUMBS
    diagnostics::BreadcrumbAllocatorArray submittedBreadcrumbAllocators{};
    sync::PipelineArray<diagnostics::BreadcrumbRange> submittedBreadcrumbRanges{};
    const auto captureBreadcrumbs = [&submittedBreadcrumbAllocators,
                                     &submittedBreadcrumbRanges](CommandListBase& list) noexcept -> void
    {
        submittedBreadcrumbAllocators.appendUnique(list.m_breadcrumbAllocatorRefs);
        const sync::PipelineStage kStages[sync::kPipelineStageCount] = { sync::PipelineStage::Graphics,
                                                                         sync::PipelineStage::AsyncCompute };
        for (const sync::PipelineStage stage: kStages)
        {
            const diagnostics::BreadcrumbRange range = list.exportBreadcrumbRange(stage);
            if (range)
            {
                submittedBreadcrumbRanges[stage].insertAfter(range, submittedBreadcrumbRanges[stage].last);
            }
        }
    };
#endif

    if (primary.hasCommands())
    {
#if GP_WITH_RHI_BREADCRUMBS
        captureBreadcrumbs(primary);
#endif
        executeList(primary);
        executedImmediate = true;
    }
#if GP_WITH_RHI_BREADCRUMBS
    else if (primary.m_activePipelines != sync::PipelineStage::None)
    {
        captureBreadcrumbs(primary);
        primary.m_breadcrumbAllocatorRefs.clear();
        primary.m_breadcrumbAllocator.reset();
        for (CommandListBase::GPUBreadcrumbPipelineState& gpuState: primary.m_gpuBreadcrumbs)
        {
            gpuState.list = diagnostics::BreadcrumbList{};
        }
    }
#endif

    // Gather active contexts from the immediate list in both queued and bypass modes.
    if (executedImmediate || primary.m_activePipelines != sync::PipelineStage::None)
    {
        for (IComputeContext* const ctx: primary.m_contexts)
        {
            appendUniqueContext(finalizeArgs.contexts, ctx);
        }
        primary.detachContexts();
    }

    for (CommandListBase* const cmdList: additionalCommandLists)
    {
        if (cmdList != nullptr && cmdList->hasCommands())
        {
#if GP_WITH_RHI_BREADCRUMBS
            captureBreadcrumbs(*cmdList);
#endif
            executeList(*cmdList);
            for (IComputeContext* const ctx: cmdList->m_contexts)
            {
                appendUniqueContext(finalizeArgs.contexts, ctx);
            }
            cmdList->detachContexts();
        }
    }

    DynamicRHI* const rhi = getDynamicRHI();
    if (rhi != nullptr)
    {
        if (!finalizeArgs.contexts.isEmpty())
        {
            FinalizeContextsResult finalizeResult{};
            rhi->finalizeContexts(std::move(finalizeArgs), finalizeResult);
            if (!finalizeResult.commandLists.isEmpty())
            {
#if GP_WITH_RHI_BREADCRUMBS
                for (IPlatformCommandList* const platformCmdList: finalizeResult.commandLists)
                {
                    if (platformCmdList != nullptr)
                    {
                        platformCmdList->breadcrumbAllocators.appendUnique(submittedBreadcrumbAllocators);
                        if (!platformCmdList->breadcrumbRange &&
                            submittedBreadcrumbRanges[sync::PipelineStage::Graphics])
                        {
                            platformCmdList->breadcrumbRange = submittedBreadcrumbRanges[sync::PipelineStage::Graphics];
                        }
                        else if (
                            !platformCmdList->breadcrumbRange &&
                            submittedBreadcrumbRanges[sync::PipelineStage::AsyncCompute]
                        )
                        {
                            platformCmdList->breadcrumbRange =
                                submittedBreadcrumbRanges[sync::PipelineStage::AsyncCompute];
                        }
                    }
                }
#endif
                SubmitCommandListsArgs submitArgs{};
                submitArgs.commandLists = std::move(finalizeResult.commandLists);
                submitArgs.flags = submitFlags;
                rhi->submitCommandLists(std::move(submitArgs));
            }
        }
    }

    if ((submitFlags & SubmitFlags::DeleteResources) != SubmitFlags::None)
    {
        if (resourcesToDelete != nullptr)
        {
            resource::ResourceDeletionQueue::deleteResources(
                gp::ConstVectorView<resource::Resource*>(resourcesToDelete->data(), resourcesToDelete->size())
            );
            resourcesToDelete->clear();
        }
        else
        {
            const bool includeExtended = resource::ResourceDeletionQueue::shouldIncludeExtendedLifetimeResources();
            resource::ResourceDeletionQueue::flushPendingDeletes(includeExtended);
        }
        if (rhi != nullptr)
        {
            rhi->processDeleteQueue();
        }
    }

    if ((submitFlags & SubmitFlags::EndFrame) != SubmitFlags::None && rhi != nullptr)
    {
        if (endFrameArgs != nullptr)
        {
            rhi->endFrame(*endFrameArgs);
        }
        else
        {
            rhi->endFrameRenderThread();
        }
    }
}

void CommandListExecutor::immediateFlush(const ImmediateFlushType type, const SubmitFlags submitFlags) noexcept
{
    switch (type)
    {
    case ImmediateFlushType::WaitForOutstandingTasksOnly:
        return;

    case ImmediateFlushType::DispatchToRHIThread:
        submit({}, submitFlags | SubmitFlags::SubmitToGPU);
        break;

    case ImmediateFlushType::FlushRHIThread:
        submit({}, submitFlags | SubmitFlags::SubmitToGPU | SubmitFlags::FlushRHIThread);
        break;

    case ImmediateFlushType::FlushRHIThreadFlushResources:
        submit({}, submitFlags | SubmitFlags::SubmitToGPU | SubmitFlags::FlushRHIThread | SubmitFlags::DeleteResources);
        break;

    default:
        break;
    }
}

void CommandListExecutor::reset() noexcept
{
    stopRHIThread();
    m_commandListImmediate.reset();
    m_commandListImmediate.detachContexts();
    m_commandListImmediate.m_activePipeline = sync::PipelineStage::Graphics;
    m_commandListImmediate.m_initialPipeline = sync::PipelineStage::Graphics;
    m_commandListImmediate.m_persistentState = CommandListBase::PersistentState{};
    m_executedListCount = 0u;
    m_submitCount = 0u;
    m_bypass = false;
    m_bypassRequested = false;
}

CommandListExecutor& getCommandListExecutor() noexcept
{
    static CommandListExecutor s_executor{};
    return s_executor;
}

}   // namespace gp::rhi::command
