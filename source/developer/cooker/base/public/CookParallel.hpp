// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/jobs/ParallelFor.hpp"

namespace gp::cooker
{

/// @brief Calls `body(index)` once for each index in `[0, count)`, on at most `maxLanes` jobs at a time.
/// @details Cook items differ in cost by orders of magnitude, so each lane claims the next index when it is done with
///          the last one, instead of getting a fixed share. `maxLanes` also bounds the memory of the items in flight.
///          Lanes run on `Large512KiB` fibers: the third-party mesh and texture libraries need more than 64 KiB.
/// @note Returns once every index is done. `body` may itself fan out onto `jobSystem`, but must not hold a lock while
///       it does: a lane that waits can resume after another lane ran on its thread.
/// @tparam InBody Callable `(UInt32 index) -> void`, safe to call concurrently for different indices.
/// @param[in,out] jobSystem Job system, or nullptr to run on the calling thread.
/// @param[in] count Number of items.
/// @param[in] maxLanes Most items in flight.
/// @param[in] body Work of one item.
template <typename InBody>
void cookInParallel(
    gp::thread::JobSystem* const jobSystem, const UInt32 count, const UInt32 maxLanes, const InBody& body
) noexcept
{
    struct Lanes
    {
        const InBody* body{ nullptr };
        UInt32 count{ 0u };
        gp::thread::Atomic<UInt32> next{ 0u };
    };

    Lanes lanes{};
    lanes.body = &body;
    lanes.count = count;
    const auto runLane = [](const UInt32, const UInt32, void* const userData, const gp::thread::JobContext&) -> void
    {
        Lanes& shared = *static_cast<Lanes*>(userData);
        for (UInt32 index = shared.next.fetchAdd(1u); index < shared.count; index = shared.next.fetchAdd(1u))
        {
            (*shared.body)(index);
        }
    };

    if (jobSystem != nullptr && jobSystem->isInitialized() && count > 1u)
    {
        gp::thread::ParallelForDesc desc{};
        desc.elementCount = gp::math::min(gp::math::min(count, maxLanes), jobSystem->getTotalWorkerSlotCount());
        desc.strategy = gp::thread::JobSplitStrategy::FixedBatchSize;
        desc.stackTier = gp::thread::FiberStackTier::Large512KiB;
        static_cast<void>(gp::thread::ParallelFor::dispatchWithDesc(*jobSystem, desc, runLane, &lanes));
    }
    // Serial path, and whatever a failed dispatch left unclaimed.
    runLane(0u, 1u, &lanes, gp::thread::JobContext{});
}

}   // namespace gp::cooker
