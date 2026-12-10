// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "execution/RDGWorkerCommandPool.hpp"
#include "commands/CommandList.hpp"
#include "threading/jobs/JobSystem.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

constexpr gp::UInt32 kItemCount = 256u;

/// @brief Shared state of the parallel recording test; each item writes only its own `lists[index]` entry.
struct RecordContext
{
    RDGWorkerCommandPool* pool{ nullptr };
    rhi::command::CommandList* lists[kItemCount]{};
};

void recordBatch(
    const gp::UInt32 startIndex, const gp::UInt32 count, void* const userData, const gp::thread::JobContext& context
) noexcept
{
    RecordContext* const ctx = static_cast<RecordContext*>(userData);
    for (gp::UInt32 i = startIndex; i < startIndex + count; ++i)
    {
        rhi::command::CommandList& cmdList = ctx->pool->acquire(context);
        cmdList.setStencilRef(i);
        ctx->lists[i] = &cmdList;
    }
}

}   // namespace

TEST(RDGWorkerCommandPoolTest, ParallelWorkersRecordIntoDisjointLists)
{
    gp::thread::JobSystem jobSystem{};
    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 4u;
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);

    RDGWorkerCommandPool pool(jobSystem.getTotalWorkerSlotCount());
    pool.beginFrame(0u);
    RecordContext ctx{};
    ctx.pool = &pool;
    ASSERT_EQ(jobSystem.parallelFor(kItemCount, 1u, &recordBatch, &ctx), gp::thread::JobSystemResult::Success);
    jobSystem.shutdown();

    // Every item got its own list and recorded exactly one packet into it: no list was shared between threads.
    gp::UInt32 acquired = 0u;
    for (gp::UInt32 worker = 0u; worker < pool.getWorkerSlotCount(); ++worker)
    {
        acquired += pool.getAcquiredCount(worker);
    }
    EXPECT_EQ(acquired, kItemCount);
    EXPECT_EQ(pool.getCreatedCount(), kItemCount);
    for (gp::UInt32 i = 0u; i < kItemCount; ++i)
    {
        ASSERT_NE(ctx.lists[i], nullptr);
        EXPECT_EQ(ctx.lists[i]->getNumCommands(), 1u) << "item " << i;
    }
}

TEST(RDGWorkerCommandPoolTest, RecyclesEachFrameRowAfterThreeFramesInFlight)
{
    RDGWorkerCommandPool pool(2u);
    rhi::command::CommandList* perFrame[RDGWorkerCommandPool::kFramesInFlight]{};
    for (gp::UInt32 frame = 0u; frame < RDGWorkerCommandPool::kFramesInFlight; ++frame)
    {
        pool.beginFrame(frame);
        rhi::command::CommandList& cmdList = pool.acquire(1u);
        cmdList.setStencilRef(frame);
        perFrame[frame] = &cmdList;
    }
    // Frames still in flight keep their recordings untouched.
    EXPECT_NE(perFrame[0], perFrame[1]);
    EXPECT_NE(perFrame[1], perFrame[2]);
    EXPECT_EQ(perFrame[0]->getNumCommands(), 1u);
    EXPECT_EQ(perFrame[1]->getNumCommands(), 1u);

    // Frame 3 reuses frame 0's row: same list, reset, and nothing new is created.
    pool.beginFrame(RDGWorkerCommandPool::kFramesInFlight);
    EXPECT_EQ(pool.getAcquiredCount(1u), 0u);
    rhi::command::CommandList& recycled = pool.acquire(1u);
    EXPECT_EQ(&recycled, perFrame[0]);
    EXPECT_FALSE(recycled.hasCommands());
    EXPECT_EQ(pool.getCreatedCount(), RDGWorkerCommandPool::kFramesInFlight);
    EXPECT_EQ(perFrame[1]->getNumCommands(), 1u) << "Only the recycled row is reset.";
}

}   // namespace gp::rdg::tests
