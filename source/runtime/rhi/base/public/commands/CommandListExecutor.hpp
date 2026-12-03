// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandEnums.hpp"
#include "commands/CommandForward.hpp"       // IWYU pragma: keep
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"
#include "device/DeviceForward.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "RHIBase.hpp"

namespace gp::rhi::command
{

/// @brief Central orchestrator managing the singleton `CommandListImmediate`, bypass latching, command replay, and
///        deferred resource deletion submission.
/// @details Coordinates the render-thread command stream lifecycle: latches bypass mode safely between frames,
///          replays recorded `CommandListBase` packet streams into `DynamicRHI` contexts, finalizes and submits
///          platform command lists, and drains `ResourceDeletionQueue` batches when `SubmitFlags::DeleteResources`
///          is set.
///
///          **RHI thread.** By default `submit()` replays on the calling (render) thread. After `startRHIThread()`,
///          `submit()` only *dispatches*: it moves the immediate list's packets into a batch and a dedicated
///          `NamedThread::RHI` OS thread replays the batches in order, so the render thread records frame N+1 while
///          the RHI thread translates frame N. The pipeline is bounded twice: at most `kMaxQueuedBatches` batches
///          are in flight, and `CommandListImmediate::endFrame()` returns only once the previous frame has retired.
///          `SubmitFlags::FlushRHIThread` (readbacks, locks, GPU idle waits) blocks until every batch has retired.
class GP_RHI_API CommandListExecutor final
{
public:
    /// @brief Constructs the executor with bypass mode disabled until explicitly latched.
    CommandListExecutor() noexcept;

    CommandListExecutor(const CommandListExecutor&) = delete;
    CommandListExecutor& operator=(const CommandListExecutor&) = delete;
    CommandListExecutor(CommandListExecutor&&) = delete;
    CommandListExecutor& operator=(CommandListExecutor&&) = delete;

    /// @brief Stops the RHI thread, if any, and destroys the executor.
    ~CommandListExecutor() noexcept;

public:
    /// @brief Batches the RHI thread can hold before `submit()` waits for one to retire.
    static constexpr gp::UInt32 kMaxQueuedBatches = 8u;

    /// @brief Returns the immediate command list of the calling thread.
    /// @details On the RHI thread, while a batch is replayed, this is the list being replayed: backend code that
    ///          reaches for "the immediate list" from inside a command (viewport present, end of frame) must not touch
    ///          the list the render thread is recording into.
    /// @return Mutable reference to the engine's immediate command list.
    [[nodiscard]] CommandListImmediate& getImmediateCommandList() noexcept;

    /// @brief Starts the dedicated RHI thread; later `submit()` calls replay on it.
    /// @note Render thread only. Fails while bypass is active, since bypass runs commands on the recording thread.
    /// @return True when the thread runs (or already ran).
    bool startRHIThread() noexcept;

    /// @brief Waits for every dispatched batch to retire, then joins the RHI thread; `submit()` replays inline again.
    /// @note Render thread only. No-op when the thread is not running.
    void stopRHIThread() noexcept;

    /// @brief Reports whether `submit()` dispatches to the RHI thread.
    /// @return True between `startRHIThread()` and `stopRHIThread()`.
    [[nodiscard]] GP_FORCEINLINE_HINT bool isRHIThreadRunning() const noexcept
    {
        return m_rhiThread.isValid();
    }

    /// @brief Blocks until the RHI thread has replayed every dispatched batch.
    /// @note Render thread only. Packets still recorded in the immediate list are not dispatched; use
    ///       `immediateFlush(ImmediateFlushType::FlushRHIThread)` to flush them too.
    void waitForRHIThread() noexcept;

    /// @brief Reports whether bypass mode is currently active (commands execute directly into `ICommandContext`).
    /// @return True when bypass mode is enabled.
    [[nodiscard]] GP_FORCEINLINE_HINT bool bypass() const noexcept
    {
        return m_bypass;
    }

    /// @brief Requests enabling or disabling bypass mode on the next `latchBypass()` boundary.
    /// @param[in] enableBypass True to execute immediate commands directly without packet queuing.
    void setBypassRequested(const bool enableBypass) noexcept
    {
        m_bypassRequested = enableBypass;
    }

    /// @brief Reports whether bypass mode has been requested for the next latch point.
    /// @return Requested bypass flag.
    [[nodiscard]] GP_FORCEINLINE_HINT bool isBypassRequested() const noexcept
    {
        return m_bypassRequested;
    }

    /// @brief Applies `isBypassRequested()` to the live bypass flag after flushing any queued immediate commands.
    void latchBypass() noexcept;

    /// @brief Immediately enables or disables bypass mode, flushing queued immediate commands first.
    /// @param[in] enableBypass True for synchronous bypass execution; false for queued command packet recording.
    void setBypass(bool enableBypass) noexcept;

    /// @brief Replays a single command list's recorded packets into backend contexts and resets its arena.
    /// @param[in,out] cmdList Command list to execute.
    void executeList(CommandListBase& cmdList) noexcept;

    /// @brief Executes queued immediate commands plus `additionalCommandLists`, finalizes backend contexts, submits
    ///        platform command lists to `DynamicRHI`, and optionally drains deferred resource deletions.
    /// @param[in] additionalCommandLists Optional span of deferred command lists to execute after the immediate list.
    /// @param[in] submitFlags Bitflags controlling resource deletion and submission behavior.
    void submit(
        gp::ConstVectorView<CommandListBase*> additionalCommandLists = {}, SubmitFlags submitFlags = SubmitFlags::None
    ) noexcept;

    /// @brief Executes a flush on the immediate command list according to `type` and `submitFlags`.
    /// @param[in] type Requested flush granularity.
    /// @param[in] submitFlags Submission bitflags.
    void immediateFlush(ImmediateFlushType type, SubmitFlags submitFlags = SubmitFlags::None) noexcept;

    /// @brief Returns the cumulative count of command list executions performed by this executor (for diagnostics).
    /// @return Total executed command list count since startup or `reset()`.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt64 getExecutedListCount() const noexcept
    {
        return m_executedListCount;
    }

    /// @brief Returns the cumulative count of `submit()` calls processed by this executor (for diagnostics).
    /// @return Total submission count since startup or `reset()`.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt64 getSubmitCount() const noexcept
    {
        return m_submitCount;
    }

    /// @brief Stops the RHI thread, resets the immediate command list and diagnostic counters (used during `rhiExit()`
    ///        and unit tests).
    void reset() noexcept;

private:
    /// @brief RHI thread, its batch ring and the counters the two threads synchronize on.
    struct RHIThreadState;

    /// @brief Replays `primary` then `additionalCommandLists`, finalizes and submits their contexts, then runs the
    ///        deletion and end-of-frame work `submitFlags` asks for.
    /// @param[in,out] primary Immediate list (inline) or the batch's replay list (RHI thread).
    /// @param[in] additionalCommandLists Deferred command lists replayed after `primary`.
    /// @param[in] submitFlags Submission bitflags.
    /// @param[in,out] resourcesToDelete Deletions gathered at dispatch; null deletes everything pending instead.
    /// @param[in] endFrameArgs Frame metadata latched at dispatch; null latches it here.
    void submitInternal(
        CommandListBase& primary,
        gp::ConstVectorView<CommandListBase*> additionalCommandLists,
        SubmitFlags submitFlags,
        gp::Vector<resource::Resource*>* resourcesToDelete,
        const EndFrameArgs* endFrameArgs
    ) noexcept;

    /// @brief Moves the immediate list's packets into the next batch slot and wakes the RHI thread.
    /// @param[in] additionalCommandLists Deferred command lists; they must stay alive until the batch retires.
    /// @param[in] submitFlags Submission bitflags.
    void dispatchToRHIThread(
        gp::ConstVectorView<CommandListBase*> additionalCommandLists, SubmitFlags submitFlags
    ) noexcept;

    /// @brief Blocks until `retiredBatchCount` reaches `target` (wrap-around safe).
    /// @param[in] target Dispatch count to wait for.
    void waitForRetiredBatches(gp::UInt32 target) noexcept;

    /// @brief RHI thread entry point: replays dispatched batches in order, parks on a futex when idle.
    /// @param[in] userData The owning `CommandListExecutor`.
    /// @return Thread exit code (always 0).
    static gp::UInt32 rhiThreadMain(void* userData) noexcept;

    /// @brief RHI thread state; null while commands replay inline.
    gp::UniquePtr<RHIThreadState> m_rhiThread{};

    /// @brief Engine-wide immediate command list instance.
    CommandListImmediate m_commandListImmediate{};

    /// @brief Cumulative count of `executeList()` calls.
    gp::UInt64 m_executedListCount{ 0u };

    /// @brief Cumulative count of `submit()` calls.
    gp::UInt64 m_submitCount{ 0u };

    /// @brief Active bypass mode flag.
    bool m_bypass{ false };

    /// @brief Pending bypass mode value latched at frame/flush boundaries.
    bool m_bypassRequested{ false };
};

/// @brief Returns the global `CommandListExecutor` singleton.
/// @return Mutable reference to the process-wide `CommandListExecutor`.
[[nodiscard]] GP_RHI_API CommandListExecutor& getCommandListExecutor() noexcept;

/// @brief Convenience accessor returning the global `CommandListImmediate` singleton.
/// @return Mutable reference to `getCommandListExecutor().getImmediateCommandList()`.
[[nodiscard]] inline CommandListImmediate& getImmediateCommandList() noexcept
{
    return getCommandListExecutor().getImmediateCommandList();
}

}   // namespace gp::rhi::command
