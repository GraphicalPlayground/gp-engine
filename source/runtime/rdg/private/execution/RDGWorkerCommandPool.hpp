// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandList.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/HardwareConstants.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "RDGBase.hpp"
#include "threading/jobs/JobSystemTypes.hpp"

namespace gp::rdg
{

/// @brief Per-worker pools of deferred `rhi::command::CommandList`s for parallel pass recording.
/// @details The pool is a `kFramesInFlight x workerSlotCount` grid of slots. A job reads its
///          `JobContext::workerIndex` and takes the next free list from its own slot in the current frame's row, so
///          no two threads ever touch the same slot: no lock, no atomic, and each slot sits on its own cache line so
///          neighbouring workers do not false-share the `used` counter they bump.
///
///          Lists are never freed during play. `beginFrame()` selects row `frameIndex % kFramesInFlight` and resets the
///          lists it handed out three frames earlier, by which point that frame's recording has been submitted. A list
///          therefore keeps its packet pages and scratch allocators warm across frames.
/// @note Not thread-safe across slots by design: `acquire()` for slot `w` must only run on worker `w`, which the job
///       system guarantees for `getCurrentJobContext().workerIndex`. `beginFrame()` runs single-threaded.
class GP_RDG_API RDGWorkerCommandPool final
{
public:
    /// @brief Number of frame rows recycled round-robin.
    static constexpr gp::UInt32 kFramesInFlight = 3u;

    /// @brief Creates an empty pool for `workerSlotCount` job-system slots (`JobSystem::getTotalWorkerSlotCount()`).
    /// @param[in] workerSlotCount Worker slot count, clamped to `[1, kMaxJobSystemWorkerSlots]`.
    explicit RDGWorkerCommandPool(gp::UInt32 workerSlotCount) noexcept;

    /// @brief Destroys every list (resetting any that were never submitted).
    ~RDGWorkerCommandPool() noexcept;

    RDGWorkerCommandPool(const RDGWorkerCommandPool&) = delete;
    RDGWorkerCommandPool& operator=(const RDGWorkerCommandPool&) = delete;

    /// @brief Selects the row for `frameIndex` and resets every list it handed out `kFramesInFlight` frames ago.
    /// @param[in] frameIndex Monotonically increasing frame counter.
    void beginFrame(gp::UInt64 frameIndex) noexcept;

    /// @brief Hands out the next free list of worker `workerIndex` in the current frame, creating one if needed.
    /// @param[in] workerIndex `JobContext::workerIndex` of the calling worker (`< getWorkerSlotCount()`).
    /// @return A reset deferred command list owned by the pool.
    [[nodiscard]] rhi::command::CommandList& acquire(gp::UInt32 workerIndex) noexcept;

    /// @brief Convenience overload reading the worker index from `context`.
    /// @param[in] context Job context of the calling worker.
    /// @return A reset deferred command list owned by the pool.
    [[nodiscard]] rhi::command::CommandList& acquire(const gp::thread::JobContext& context) noexcept;

    /// @brief Returns the number of worker slots per frame row.
    /// @return Worker slot count.
    [[nodiscard]] gp::UInt32 getWorkerSlotCount() const noexcept;

    /// @brief Returns how many lists worker `workerIndex` has taken in the current frame.
    /// @param[in] workerIndex Worker slot.
    /// @return Lists handed out this frame.
    [[nodiscard]] gp::UInt32 getAcquiredCount(gp::UInt32 workerIndex) const noexcept;

    /// @brief Returns how many lists exist across every row and worker.
    /// @return Total created lists (only ever grows).
    [[nodiscard]] gp::UInt32 getCreatedCount() const noexcept;

private:
    /// @brief One worker's lists for one frame row, padded to its own cache line.
    struct alignas(gp::memory::HardwareConstants::cacheLineSize) WorkerSlot
    {
        gp::Vector<gp::UniquePtr<rhi::command::CommandList>> lists{};
        gp::UInt32 used{ 0u };
    };

    static_assert(
        sizeof(WorkerSlot) % gp::memory::HardwareConstants::cacheLineSize == 0u,
        "WorkerSlot must fill whole cache lines so adjacent workers never share one."
    );

    [[nodiscard]] WorkerSlot& getSlot(gp::UInt32 workerIndex) noexcept;
    [[nodiscard]] const WorkerSlot& getSlot(gp::UInt32 workerIndex) const noexcept;

    gp::UniquePtr<WorkerSlot[]> m_slots{};
    gp::UInt32 m_workerSlotCount{ 1u };
    gp::UInt32 m_frameRow{ 0u };
};

}   // namespace gp::rdg
