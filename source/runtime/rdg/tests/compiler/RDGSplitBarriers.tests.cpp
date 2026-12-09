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
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;

/// @brief Pass data for passes that only declare accesses.
struct EmptyPassData
{};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", 32, 32, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        );
}

/// @brief Null RHI wrapped by `ValidationRHI`, so every split begin/end pair is checked while recording.
class RDGSplitBarriersTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGSplitBarriersTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(rhi::kNullRHIModuleName);
        ASSERT_NE(module, nullptr);
        ASSERT_EQ(module->getInterfaceTag(), rhi::IDynamicRHIModule::kInterfaceTag);
        rhi::DynamicRHI* const nullRHI = static_cast<rhi::IDynamicRHIModule*>(module)->createRHI();
        ASSERT_NE(nullRHI, nullptr);

        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(nullRHI));
        rhi::rhiPostInit();

        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        if (rhi::hasValidDynamicRHI())
        {
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
        rhi::validation::clearValidationFailures();
    }

    /// @brief Adds a never-culled compute pass writing `written` as UAV and reading `read` (if valid) as SRV.
    RDGPassHandle addComputePass(const char* const name, const RDGTextureHandle written, const RDGTextureHandle read)
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [written, read](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            if (written.isValid())
            {
                EXPECT_TRUE(builder.writeTexture(written, ResourceAccess::UAVCompute));
            }
            if (read.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read, ResourceAccess::SRVCompute));
            }
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        );
    }

    /// @brief Adds a never-culled raster pass drawing into `target` with the given actions.
    RDGPassHandle addRasterPass(
        const char* const name,
        const RDGTextureHandle target,
        const RenderTargetLoadAction load,
        const RDGPassFlags extraFlags = RDGPassFlags::None
    )
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Raster | RDGPassFlags::NeverCull | extraFlags,
            [target, load](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeRenderTarget(0u, target, load, RenderTargetStoreAction::Store));
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        );
    }

    [[nodiscard]] const RDGPassNode& node(const RDGPassHandle pass) const noexcept
    {
        const RDGPassNode* const result = m_builder.getPassNode(pass);
        EXPECT_NE(result, nullptr);
        return *result;
    }

    /// @brief Compiles both stages, executes, and checks the validation layer stayed silent.
    void executeAndExpectNoValidationErrors()
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        ASSERT_TRUE(m_builder.execute(cmdList));
        cmdList.immediateFlush();
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
    }
};

}   // namespace

TEST_F(RDGSplitBarriersTest, SplitsBarrierAcrossUnrelatedPass)
{
    const RDGTextureHandle shared = m_builder.createTexture("Shared", makeTextureDesc());
    const RDGTextureHandle unrelated = m_builder.createTexture("Unrelated", makeTextureDesc());
    const RDGPassHandle producer = addComputePass("Producer", shared, RDGTextureHandle{});
    static_cast<void>(addComputePass("Unrelated", unrelated, RDGTextureHandle{}));
    const RDGPassHandle consumer = addComputePass("Consumer", RDGTextureHandle{}, shared);

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);

    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    ASSERT_EQ(graph.splitTransitionCount, 1u);
    const RDGSplitTransition& split = graph.splitTransitions[0];
    EXPECT_EQ(split.beginAfterOrder, node(producer).compiledOrder);
    EXPECT_EQ(split.endBeforeOrder, node(consumer).compiledOrder);
    ASSERT_NE(split.transition, nullptr);
    ASSERT_EQ(split.infos.size(), 1u);
    EXPECT_EQ(split.infos[0].accessBefore, ResourceAccess::UAVCompute);
    EXPECT_EQ(split.infos[0].accessAfter, ResourceAccess::SRVCompute);
    EXPECT_EQ(graph.splitBeginOrder[0], 0u);

    // The consumer's only state change moved into the split, so its prologue is empty.
    EXPECT_EQ(node(consumer).prologueTransition, nullptr);

    executeAndExpectNoValidationErrors();
    EXPECT_EQ(m_builder.getCompiledGraph().splitTransitions[0].transition, nullptr);
}

TEST_F(RDGSplitBarriersTest, ImmediateNeighborsKeepASingleBarrier)
{
    const RDGTextureHandle shared = m_builder.createTexture("Shared", makeTextureDesc());
    static_cast<void>(addComputePass("Producer", shared, RDGTextureHandle{}));
    const RDGPassHandle consumer = addComputePass("Consumer", RDGTextureHandle{}, shared);

    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);

    EXPECT_EQ(m_builder.getCompiledGraph().splitTransitionCount, 0u);
    ASSERT_EQ(node(consumer).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(consumer).prologueTransitionInfos[0].accessAfter, ResourceAccess::SRVCompute);

    executeAndExpectNoValidationErrors();
}

TEST_F(RDGSplitBarriersTest, SplitsAreGroupedPerProducerAndPairedInOrder)
{
    const RDGTextureHandle first = m_builder.createTexture("First", makeTextureDesc());
    const RDGTextureHandle second = m_builder.createTexture("Second", makeTextureDesc());
    const RDGTextureHandle unrelated = m_builder.createTexture("Unrelated", makeTextureDesc());
    const RDGPassHandle producerA = addComputePass("ProducerA", first, RDGTextureHandle{});
    const RDGPassHandle producerB = addComputePass("ProducerB", second, RDGTextureHandle{});
    static_cast<void>(addComputePass("Unrelated", unrelated, RDGTextureHandle{}));
    const RDGPassHandle consumer = m_builder.addPass<EmptyPassData>(
        "Consumer",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [first, second](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(second, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.readTexture(first, ResourceAccess::SRVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    );

    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);

    // One batch per producer, each ending before the shared consumer; begin order follows producer order.
    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    ASSERT_EQ(graph.splitTransitionCount, 2u);
    const gp::UInt32 consumerOrder = node(consumer).compiledOrder;
    for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
    {
        EXPECT_EQ(graph.splitTransitions[i].endBeforeOrder, consumerOrder);
        EXPECT_EQ(graph.splitTransitions[i].infos.size(), 1u);
        EXPECT_GT(graph.splitTransitions[i].endBeforeOrder, graph.splitTransitions[i].beginAfterOrder + 1u);
    }
    EXPECT_EQ(graph.splitTransitions[graph.splitBeginOrder[0]].beginAfterOrder, node(producerA).compiledOrder);
    EXPECT_EQ(graph.splitTransitions[graph.splitBeginOrder[1]].beginAfterOrder, node(producerB).compiledOrder);
    EXPECT_EQ(node(consumer).prologueTransition, nullptr);

    executeAndExpectNoValidationErrors();
}

TEST_F(RDGSplitBarriersTest, SubsetReadsDelayTheSplitBegin)
{
    // The middle pass reads in a state the consumer does not share, so the split may only begin after that read.
    const RDGTextureHandle shared = m_builder.createTexture("Shared", makeTextureDesc());
    const RDGTextureHandle unrelated = m_builder.createTexture("Unrelated", makeTextureDesc());
    static_cast<void>(addComputePass("Producer", shared, RDGTextureHandle{}));
    const RDGPassHandle copy = m_builder.addPass<EmptyPassData>(
        "CopyRead",
        RDGPassFlags::Copy | RDGPassFlags::NeverCull,
        [shared](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(shared, ResourceAccess::CopySrc));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    );
    static_cast<void>(addComputePass("Unrelated", unrelated, RDGTextureHandle{}));
    const RDGPassHandle consumer = addComputePass("Consumer", RDGTextureHandle{}, shared);

    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);

    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    ASSERT_EQ(graph.splitTransitionCount, 1u);
    EXPECT_EQ(graph.splitTransitions[0].beginAfterOrder, node(copy).compiledOrder);
    EXPECT_EQ(graph.splitTransitions[0].endBeforeOrder, node(consumer).compiledOrder);
    ASSERT_EQ(graph.splitTransitions[0].infos.size(), 1u);
    EXPECT_EQ(graph.splitTransitions[0].infos[0].accessBefore, ResourceAccess::CopySrc);

    executeAndExpectNoValidationErrors();
}

TEST_F(RDGSplitBarriersTest, MergesAdjacentRasterPassesSharingTargets)
{
    const RDGTextureHandle color = m_builder.createTexture("Color", makeTextureDesc());
    const RDGPassHandle base = addRasterPass("Base", color, RenderTargetLoadAction::Clear);
    const RDGPassHandle decals = addRasterPass("Decals", color, RenderTargetLoadAction::Load);
    const RDGPassHandle overlay = addRasterPass("Overlay", color, RenderTargetLoadAction::Load);
    // A clear needs its own render pass, so it can never continue the previous one.
    const RDGPassHandle restart = addRasterPass("Restart", color, RenderTargetLoadAction::Clear);
    const RDGPassHandle manual =
        addRasterPass("Manual", color, RenderTargetLoadAction::Load, RDGPassFlags::SkipRenderPass);

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);

    EXPECT_EQ(result.mergedPassCount, 2u);
    EXPECT_EQ(m_builder.getCompiledGraph().mergedPassCount, 2u);
    EXPECT_FALSE(node(base).isMergedWithPrevious);
    EXPECT_TRUE(node(decals).isMergedWithPrevious);
    EXPECT_TRUE(node(overlay).isMergedWithPrevious);
    EXPECT_FALSE(node(restart).isMergedWithPrevious);
    EXPECT_FALSE(node(manual).isMergedWithPrevious);

    executeAndExpectNoValidationErrors();
}

TEST_F(RDGSplitBarriersTest, BarrierBetweenRasterPassesPreventsMerge)
{
    const RDGTextureHandle color = m_builder.createTexture("Color", makeTextureDesc());
    const RDGTextureHandle sampled = m_builder.createTexture("Sampled", makeTextureDesc());
    static_cast<void>(addComputePass("ProduceSampled", sampled, RDGTextureHandle{}));
    const RDGPassHandle base = addRasterPass("Base", color, RenderTargetLoadAction::Clear);
    const RDGPassHandle shading = m_builder.addPass<EmptyPassData>(
        "Shading",
        RDGPassFlags::Raster | RDGPassFlags::NeverCull,
        [color, sampled](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeRenderTarget(0u, color, RenderTargetLoadAction::Load, RenderTargetStoreAction::Store));
        EXPECT_TRUE(builder.readTexture(sampled, ResourceAccess::SRVGraphics));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    );

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);

    // `Sampled` changes state right before `Shading` (split or not), and no barrier may sit inside a render pass.
    ASSERT_EQ(node(base).compiledOrder + 1u, node(shading).compiledOrder);
    EXPECT_EQ(result.mergedPassCount, 0u);
    EXPECT_FALSE(node(shading).isMergedWithPrevious);

    executeAndExpectNoValidationErrors();
}

}   // namespace gp::rdg::tests
