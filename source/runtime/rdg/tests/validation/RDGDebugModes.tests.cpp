// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "validation/RDGDebugModes.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "builder/RDGPass.hpp"
#include "compiler/RDGAsyncCompute.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGParallelExecutor.hpp"
#include "execution/RDGWorkerCommandPool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/RDGTransientAllocator.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "threading/jobs/JobSystem.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kMaxRecordedPasses = 8u;

/// @brief Pass data for passes that only declare accesses.
struct EmptyPassData
{};

/// @brief Execution order observed by the pass callbacks.
struct ExecutionLog
{
    gp::UInt32 order[kMaxRecordedPasses]{};
    gp::UInt32 count{ 0u };
};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", 32, 32, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        );
}

/// @brief Graph helpers shared by the null and Vulkan suites.
template <typename InDeviceTest>
class RDGDebugModeGraphTest : public InDeviceTest
{
protected:
    ExecutionLog m_log{};

    /// @brief Adds a never-culled compute pass writing `written` as UAV, reading `read` (if valid) as SRV, and logging
    ///        `id` when it executes.
    RDGPassHandle addComputePass(
        const char* const name, const gp::UInt32 id, const RDGTextureHandle written, const RDGTextureHandle read
    ) noexcept
    {
        ExecutionLog* const log = &m_log;
        return this->m_builder.template addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [written, read](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeTexture(written, ResourceAccess::UAVCompute));
            if (read.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read, ResourceAccess::SRVCompute));
            }
        },
            [log, id](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
            log->order[log->count++] = id;
        }
        );
    }

    /// @brief Adds a never-culled raster pass drawing into `target`.
    RDGPassHandle addRasterPass(
        const char* const name, const gp::UInt32 id, const RDGTextureHandle target, const RenderTargetLoadAction load
    ) noexcept
    {
        ExecutionLog* const log = &m_log;
        return this->m_builder.template addPass<EmptyPassData>(
            name,
            RDGPassFlags::Raster | RDGPassFlags::NeverCull,
            [target, load](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeRenderTarget(0u, target, load, RenderTargetStoreAction::Store));
        },
            [log, id](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
            log->order[log->count++] = id;
        }
        );
    }

    /// @brief Builds a graph that normally merges two raster passes and splits one barrier across an unrelated pass.
    void addMergeAndSplitGraph() noexcept
    {
        const RDGTextureHandle color = this->m_builder.createTexture("Color", makeTextureDesc());
        const RDGTextureHandle shared = this->m_builder.createTexture("Shared", makeTextureDesc());
        const RDGTextureHandle unrelated = this->m_builder.createTexture("Unrelated", makeTextureDesc());
        const RDGTextureHandle consumed = this->m_builder.createTexture("Consumed", makeTextureDesc());
        static_cast<void>(addRasterPass("Base", 0u, color, RenderTargetLoadAction::Clear));
        static_cast<void>(addRasterPass("Decals", 1u, color, RenderTargetLoadAction::Load));
        static_cast<void>(addComputePass("Producer", 2u, shared, RDGTextureHandle{}));
        static_cast<void>(addComputePass("Unrelated", 3u, unrelated, RDGTextureHandle{}));
        static_cast<void>(addComputePass("Consumer", 4u, consumed, shared));
    }

    /// @brief Checks every pass of `addMergeAndSplitGraph()` ran once, in declaration order.
    void expectDeclarationOrder() const noexcept
    {
        ASSERT_EQ(m_log.count, 5u);
        for (gp::UInt32 i = 0u; i < m_log.count; ++i)
        {
            EXPECT_EQ(m_log.order[i], i);
        }
    }
};

using RDGDebugModeNullTest = RDGDebugModeGraphTest<RDGNullDeviceTest>;
using RDGDebugModeVulkanTest = RDGDebugModeGraphTest<RDGVulkanDeviceTest>;

/// @brief Runs a test once per serialized debug mode CVar.
class RDGSerializedModeTest
    : public RDGDebugModeNullTest
    , public ::testing::WithParamInterface<const char*>
{};

}   // namespace

TEST(RDGDebugModesTest, DefaultsAreOff)
{
    EXPECT_FALSE(isImmediateModeEnabled());
    EXPECT_FALSE(isDebugFlushGpuEnabled());
    EXPECT_FALSE(isSerializedExecutionEnabled());
}

TEST(RDGDebugModesTest, ImmediateModeSerializesWithoutFlushing)
{
    const ScopedConsoleVariable immediate("r.RDG.ImmediateMode", "1");
    ASSERT_TRUE(immediate.isValid());

    EXPECT_TRUE(isImmediateModeEnabled());
    EXPECT_FALSE(isDebugFlushGpuEnabled());
    EXPECT_TRUE(isSerializedExecutionEnabled());
}

TEST(RDGDebugModesTest, FlushGpuSerializesWithoutImmediateMode)
{
    const ScopedConsoleVariable flush("r.RDG.Debug.FlushGPU", "1");
    ASSERT_TRUE(flush.isValid());

    EXPECT_FALSE(isImmediateModeEnabled());
    EXPECT_TRUE(isDebugFlushGpuEnabled());
    EXPECT_TRUE(isSerializedExecutionEnabled());
}

TEST_P(RDGSerializedModeTest, CompilesWithoutMergesOrSameQueueSplits)
{
    const ScopedConsoleVariable mode(GetParam(), "1");
    addMergeAndSplitGraph();

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);

    EXPECT_EQ(result.mergedPassCount, 0u);
    EXPECT_EQ(m_builder.getCompiledGraph().mergedPassCount, 0u);
    EXPECT_EQ(m_builder.getCompiledGraph().splitTransitionCount, 0u);

    ASSERT_TRUE(m_builder.execute(rhi::command::getImmediateCommandList()));
    expectDeclarationOrder();
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_P(RDGSerializedModeTest, ParallelRecordingStepsAside)
{
    const ScopedConsoleVariable mode(GetParam(), "1");
    addMergeAndSplitGraph();
    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);

    gp::thread::JobSystem jobSystem{};
    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 4u;
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
    RDGWorkerCommandPool workerPool(jobSystem.getTotalWorkerSlotCount());
    RDGCompiledGraph graph = m_builder.getCompiledGraph();

    // Rejected before touching the graph, so the caller records serially.
    EXPECT_FALSE(recordPassesInParallel(
        rhi::command::getImmediateCommandList(),
        &jobSystem,
        workerPool,
        nullptr,
        graph,
        RDGResourceResolver(m_builder),
        m_arena
    ));
    EXPECT_EQ(workerPool.getCreatedCount(), 0u);

    ASSERT_TRUE(m_builder.execute(rhi::command::getImmediateCommandList(), &jobSystem));
    jobSystem.shutdown();
    expectDeclarationOrder();
}

INSTANTIATE_TEST_SUITE_P(
    RDGDebugModes, RDGSerializedModeTest, ::testing::Values("r.RDG.ImmediateMode", "r.RDG.Debug.FlushGPU")
);

TEST_F(RDGDebugModeVulkanTest, ImmediateModeTurnsOffAsyncComputeAndAliasing)
{
    const ScopedConsoleVariable async("r.RDG.AsyncCompute", "1");
    const ScopedConsoleVariable aliasing("r.RDG.TransientAliasing", "1");
    const bool hasAsync = rhi::getRHIGlobals().supportsAsyncCompute;
    const bool hasAliasing = rhi::getRHIGlobals().supportsTransientResourceAliasing;
    EXPECT_EQ(isAsyncComputeEnabled(), hasAsync);
    EXPECT_EQ(isTransientAliasingEnabled(), hasAliasing);

    const ScopedConsoleVariable immediate("r.RDG.ImmediateMode", "1");
    EXPECT_FALSE(isAsyncComputeEnabled());
    EXPECT_FALSE(isTransientAliasingEnabled());

    addMergeAndSplitGraph();
    ASSERT_TRUE(executeGraph());
    expectDeclarationOrder();
    const RDGTextureNode* const color = m_builder.getTextureNode(RDGTextureHandle::make(0u, m_builder.getGraphEpoch()));
    ASSERT_NE(color, nullptr);
    EXPECT_EQ(color->transientEntry, RDGTransientAllocator::kInvalidEntry);
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGDebugModeVulkanTest, FlushGpuKeepsAliasingButNotAsyncCompute)
{
    const ScopedConsoleVariable async("r.RDG.AsyncCompute", "1");
    const ScopedConsoleVariable aliasing("r.RDG.TransientAliasing", "1");
    const ScopedConsoleVariable flush("r.RDG.Debug.FlushGPU", "1");

    EXPECT_FALSE(isAsyncComputeEnabled());
    EXPECT_EQ(isTransientAliasingEnabled(), rhi::getRHIGlobals().supportsTransientResourceAliasing);

    addMergeAndSplitGraph();
    ASSERT_TRUE(executeGraph());
    expectDeclarationOrder();
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::rdg::tests
