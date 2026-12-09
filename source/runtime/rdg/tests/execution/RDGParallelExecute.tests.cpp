// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "execution/RDGParallelExecutor.hpp"
#include "execution/RDGWorkerCommandPool.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kPassCount = 300u;

/// @brief Empty pass payload: the passes only need their index, captured by the execute lambda.
struct EmptyPassData
{};

class RDGParallelExecuteTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    gp::Vector<gp::Byte> m_arenaStorage{};
    gp::UniquePtr<gp::memory::LinearAllocator> m_arena{};
    RDGResourcePool m_pool;
    gp::UInt64 m_frameIndex{ 0ULL };

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(rhi::kNullRHIModuleName);
        ASSERT_NE(module, nullptr);
        rhi::DynamicRHI* const nullRHI = static_cast<rhi::IDynamicRHIModule*>(module)->createRHI();
        ASSERT_NE(nullRHI, nullptr);
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(nullRHI));
        rhi::rhiPostInit();

        m_arenaStorage.resize(4u * 1024u * 1024u);
        m_arena = gp::makeUnique<gp::memory::LinearAllocator>(
            m_arenaStorage.data(), m_arenaStorage.size(), "RDGParallelExecuteTest"
        );
    }

    virtual void TearDown() override
    {
        m_pool.shutdown();
        if (rhi::hasValidDynamicRHI())
        {
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
        rhi::validation::clearValidationFailures();
    }

    /// @brief Builds, compiles and executes a 300-pass UAV chain, returning the pass order the GPU stream replayed.
    /// @param[in] jobSystem Job system to record on (`nullptr`: serial).
    /// @return Pass indices in replay order.
    [[nodiscard]] gp::Vector<gp::UInt32> runGraph(gp::thread::JobSystem* const jobSystem)
    {
        gp::Vector<gp::UInt32> replayed{};
        gp::Vector<gp::UInt32>* const log = &replayed;
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

        m_pool.beginFrame(m_frameIndex);
        RDGBuilder builder;
        builder.beginGraph(*m_arena, m_frameIndex);
        const RDGBufferHandle buffer = builder.createBuffer(
            "Chain",
            rhi::resource::BufferCreateDesc::create(
                "Chain",
                1024u,
                16u,
                rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess
            )
        );
        for (gp::UInt32 i = 0u; i < kPassCount; ++i)
        {
            static_cast<void>(builder.addPass<EmptyPassData>(
                "Chain",
                RDGPassFlags::Compute | RDGPassFlags::NeverCull,
                [buffer](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
            {
                EXPECT_TRUE(passBuilder.writeBuffer(buffer, ResourceAccess::UAVCompute));
            },
                [log, i](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
            {
                // Runs at replay, so the log shows the submitted stream's order, not the recording threads' order.
                ctx.cmdList.enqueueLambda(
                    [log, i](rhi::command::CommandList&) -> void
                {
                    log->pushBack(i);
                }
                );
            }
            ));
        }
        EXPECT_EQ(builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);
        EXPECT_TRUE(builder.execute(cmdList, jobSystem));
        cmdList.immediateFlush();
        builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_arena->reset();
        ++m_frameIndex;
        return replayed;
    }

    /// @brief Total lists the worker pool handed out for a job system of `workerSlotCount` slots this frame.
    [[nodiscard]] gp::UInt32 acquiredLists(const gp::UInt32 workerSlotCount)
    {
        RDGWorkerCommandPool& workerPool = m_pool.getWorkerCommandPool(workerSlotCount);
        gp::UInt32 total = 0u;
        for (gp::UInt32 worker = 0u; worker < workerPool.getWorkerSlotCount(); ++worker)
        {
            total += workerPool.getAcquiredCount(worker);
        }
        return total;
    }
};

}   // namespace

TEST(RDGParallelExecutePartitionTest, KeepsMergedRenderPassesInOneBatch)
{
    RDGPassNode passes[6]{};
    gp::UInt32 order[6] = { 0u, 1u, 2u, 3u, 4u, 5u };
    passes[2].isMergedWithPrevious = true;
    passes[3].isMergedWithPrevious = true;
    RDGCompiledGraph graph{};
    graph.passOrder = order;
    graph.livePassCount = 6u;

    RDGRecordingBatch batches[6]{};
    // Even size 2 would cut at order 2, inside the 1-2-3 merge: the cut moves to 4.
    ASSERT_EQ(partitionRecordingBatches(passes, graph, 3u, 1u, batches), 2u);
    EXPECT_EQ(batches[0].beginOrder, 0u);
    EXPECT_EQ(batches[0].endOrder, 4u);
    EXPECT_EQ(batches[1].beginOrder, 4u);
    EXPECT_EQ(batches[1].endOrder, 6u);

    // The minimum batch size wins over the worker count.
    ASSERT_EQ(partitionRecordingBatches(passes, graph, 64u, 6u, batches), 1u);
}

TEST_F(RDGParallelExecuteTest, SubmitsTheSerialStreamWithOneFourAndEightWorkers)
{
    const gp::Vector<gp::UInt32> serial = runGraph(nullptr);
    ASSERT_EQ(serial.size(), kPassCount);
    for (gp::UInt32 i = 0u; i < kPassCount; ++i)
    {
        ASSERT_EQ(serial[i], i);
    }

    for (const gp::UInt32 workers: { 1u, 4u, 8u })
    {
        gp::thread::JobSystem jobSystem{};
        gp::thread::JobSystemDesc desc{};
        desc.workerThreadCount = workers;
        ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
        const gp::UInt32 slots = jobSystem.getTotalWorkerSlotCount();

        const gp::Vector<gp::UInt32> parallel = runGraph(&jobSystem);
        EXPECT_GE(acquiredLists(slots), 2u) << workers << " workers: the graph was not split into batches.";
        jobSystem.shutdown();

        ASSERT_EQ(parallel.size(), serial.size()) << workers << " workers";
        for (gp::UInt32 i = 0u; i < kPassCount; ++i)
        {
            ASSERT_EQ(parallel[i], serial[i]) << workers << " workers, position " << i;
        }
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::rdg::tests
