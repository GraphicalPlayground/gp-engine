// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "execution/RDGHost.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;

/// @brief Empty pass payload.
struct EmptyPassData
{};

/// @brief What the clear pass saw at execution.
struct ClearRecord
{
    rhi::resource::Texture* resolved{ nullptr };
    rhi::resource::TextureDesc resolvedDesc{};
    gp::UInt32 executions{ 0u };
};

/// @brief `RDGBuildFunction` adding one raster pass that clears the backbuffer.
void addBackBufferClear(RDGBuilder& builder, const RDGTextureHandle backBuffer, void* const userData) noexcept
{
    ClearRecord* const record = static_cast<ClearRecord*>(userData);
    static_cast<void>(builder.addPass<EmptyPassData>(
        "ClearBackBuffer",
        RDGPassFlags::Raster,
        [backBuffer](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(
            passBuilder.writeRenderTarget(0u, backBuffer, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
    },
        [record, backBuffer](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        record->resolved = ctx.resources.getTexture(backBuffer);
        if (record->resolved != nullptr)
        {
            // Copied now: the backbuffer reference is dropped when the frame ends.
            record->resolvedDesc = record->resolved->getDesc();
        }
        ++record->executions;
    }
    ));
}

class RDGHostTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    RDGHost m_host;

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

        RDGHostDesc desc{};
        desc.width = 320u;
        desc.height = 180u;
        desc.backBufferFormat = rhi::PixelFormat::B8G8R8A8_UNorm;
        ASSERT_TRUE(m_host.initialize(desc));
    }

    virtual void TearDown() override
    {
        m_host.shutdown();
        if (rhi::hasValidDynamicRHI())
        {
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
        rhi::validation::clearValidationFailures();
    }
};

}   // namespace

TEST_F(RDGHostTest, ImportsTheSwapchainBackBufferAndPresentsWithoutValidationErrors)
{
    ASSERT_NE(m_host.getViewport(), nullptr);
    gp::thread::JobSystem jobSystem{};
    gp::thread::JobSystemDesc jobDesc{};
    jobDesc.workerThreadCount = 2u;
    ASSERT_EQ(jobSystem.initialize(jobDesc), gp::thread::JobSystemResult::Success);

    for (gp::UInt32 frame = 0u; frame < 4u; ++frame)
    {
        ClearRecord record{};
        RDGBuilder& builder = m_host.beginFrame();
        // Queried inside the frame: `beginDrawingViewport` has already moved to this frame's swapchain image.
        const rhi::resource::TextureRef expected = rhi::getDynamicRHI()->getViewportBackBuffer(m_host.getViewport());
        addBackBufferClear(builder, m_host.getBackBuffer(), &record);
        EXPECT_TRUE(m_host.endFrame(&jobSystem, true, false)) << "frame " << frame;
        EXPECT_EQ(record.executions, 1u);
        EXPECT_NE(record.resolved, nullptr);
        // The null backend hands out a fresh texture per query, so compare what the swapchain image looks like.
        EXPECT_EQ(record.resolvedDesc.format, expected->getDesc().format);
        EXPECT_EQ(record.resolvedDesc.extent, expected->getDesc().extent);
        EXPECT_EQ(record.resolvedDesc.flags, expected->getDesc().flags);
        EXPECT_FALSE(m_host.getBackBuffer().isValid()) << "The import ends with the frame.";
    }
    jobSystem.shutdown();
    EXPECT_EQ(m_host.getFrameIndex(), 4ULL);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGHostTest, RotatesThreeFrameArenasAndResetsEachOnlyWhenItComesBack)
{
    gp::USize usedAtEnd[RDGHost::kMaxFramesInFlight]{};
    for (gp::UInt32 frame = 0u; frame < RDGHost::kMaxFramesInFlight; ++frame)
    {
        ClearRecord record{};
        RDGBuilder& builder = m_host.beginFrame();
        EXPECT_TRUE(m_host.getBackBuffer().isValid());
        addBackBufferClear(builder, m_host.getBackBuffer(), &record);
        EXPECT_TRUE(m_host.endFrame(nullptr));
        usedAtEnd[frame] = m_host.getFrameArena(frame).getUsedBytes();
        EXPECT_GT(usedAtEnd[frame], 0u);
    }
    // Frames 1 and 2 left arena 0 alone.
    EXPECT_EQ(m_host.getFrameArena(0u).getUsedBytes(), usedAtEnd[0]);

    // Frame 3 takes arena 0 back and resets it before opening the graph; arenas 1 and 2 keep their frames.
    static_cast<void>(m_host.beginFrame());
    EXPECT_LT(m_host.getFrameArena(0u).getUsedBytes(), usedAtEnd[0]);
    EXPECT_EQ(m_host.getFrameArena(1u).getUsedBytes(), usedAtEnd[1]);
    EXPECT_EQ(m_host.getFrameArena(2u).getUsedBytes(), usedAtEnd[2]);
    EXPECT_TRUE(m_host.endFrame(nullptr));
}

TEST_F(RDGHostTest, ShutsDownCleanlyEvenMidFrame)
{
    ClearRecord record{};
    EXPECT_TRUE(m_host.renderFrame(nullptr, &addBackBufferClear, &record));
    EXPECT_GT(m_host.getLeasedArenaPageCount(), 0u);

    // A frame opened but never ended is dropped by shutdown.
    RDGBuilder& builder = m_host.beginFrame();
    addBackBufferClear(builder, m_host.getBackBuffer(), &record);
    m_host.shutdown();

    EXPECT_FALSE(m_host.isInitialized());
    EXPECT_EQ(m_host.getViewport(), nullptr);
    EXPECT_EQ(m_host.getLeasedArenaPageCount(), 0u);
    EXPECT_EQ(record.executions, 1u) << "The abandoned frame's pass must not run.";
    m_host.shutdown();

    // The host can come back up after a shutdown.
    RDGHostDesc desc{};
    desc.createViewport = false;
    ASSERT_TRUE(m_host.initialize(desc));
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::rdg::tests
