// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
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

/// @brief Pass data with a non-trivial destructor so payload destruction is observable.
struct CountedPassData
{
    static inline gp::UInt32 s_destroyCount{ 0u };

    ~CountedPassData() noexcept
    {
        ++s_destroyCount;
    }
};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", 64, 64, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        );
}

class RDGExecuteNullTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGExecuteNullTest" };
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

        // The validation layer wraps the backend so every barrier and command recorded by the graph is checked.
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(nullRHI));
        rhi::rhiPostInit();

        CountedPassData::s_destroyCount = 0u;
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

    [[nodiscard]] gp::String lastFailure() const noexcept
    {
        return rhi::validation::getLastValidationFailureMessage();
    }
};

}   // namespace

TEST_F(RDGExecuteNullTest, RecordsRasterComputeCopyAndExtractionWithoutValidationErrors)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const RDGTextureHandle sceneColor = m_builder.createTexture("SceneColor", makeTextureDesc());
    const RDGTextureHandle postOutput = m_builder.createTexture("PostOutput", makeTextureDesc());
    const RDGTextureHandle historyColor = m_builder.createTexture("HistoryColor", makeTextureDesc());
    const RDGBufferHandle historyBuffer = m_builder.createBuffer(
        "HistoryBuffer",
        rhi::resource::BufferCreateDesc::create(
            "HistoryBuffer",
            1024u,
            16u,
            rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
    );
    const RDGUAVHandle postUAV = m_builder.createUAV(
        postOutput,
        rhi::view::ViewDesc::createTextureUAV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    RDGPooledTextureHandle extractedColor{};
    RDGPooledBufferHandle extractedBuffer{};
    m_builder.queueTextureExtraction(historyColor, &extractedColor, ResourceAccess::SRVGraphics);
    m_builder.queueBufferExtraction(historyBuffer, &extractedBuffer, ResourceAccess::SRVCompute);

    gp::UInt32 executedMask = 0u;
    gp::UInt32* const executed = &executedMask;

    static_cast<void>(m_builder.addPass<CountedPassData>(
        "Scene",
        RDGPassFlags::Raster,
        [sceneColor](RDGPassBuilder& builder, CountedPassData&) -> void
    {
        EXPECT_TRUE(
            builder.writeRenderTarget(0u, sceneColor, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
    },
        [executed](const RDGPassExecutionContext&, const CountedPassData&) -> void
    {
        *executed |= 1u;
    }
    ));
    static_cast<void>(m_builder.addPass<CountedPassData>(
        "Post",
        RDGPassFlags::Compute,
        [sceneColor, postOutput](RDGPassBuilder& builder, CountedPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(sceneColor, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.writeTexture(postOutput, ResourceAccess::UAVCompute));
    },
        [executed, postUAV](const RDGPassExecutionContext& ctx, const CountedPassData&) -> void
    {
        rhi::view::UnorderedAccessView* const uav = ctx.resources.getUAV(postUAV);
        EXPECT_NE(uav, nullptr);
        ctx.cmdList.clearUAVFloat(uav, gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f));
        *executed |= 2u;
    }
    ));
    static_cast<void>(m_builder.addPass<CountedPassData>(
        "CopyToHistory",
        RDGPassFlags::Copy,
        [postOutput, historyColor](RDGPassBuilder& builder, CountedPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(postOutput, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.writeTexture(historyColor, ResourceAccess::CopyDest));
    },
        [executed, postOutput, historyColor](const RDGPassExecutionContext& ctx, const CountedPassData&) -> void
    {
        ctx.cmdList.copyTexture(
            ctx.resources.getTexture(postOutput),
            ctx.resources.getTexture(historyColor),
            rhi::command::CopyTextureInfo{}
        );
        *executed |= 4u;
    }
    ));
    static_cast<void>(m_builder.addPass<CountedPassData>(
        "HistoryBuffer",
        RDGPassFlags::Compute,
        [historyBuffer](RDGPassBuilder& builder, CountedPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(historyBuffer, ResourceAccess::UAVCompute));
    },
        [executed, historyBuffer](const RDGPassExecutionContext& ctx, const CountedPassData&) -> void
    {
        EXPECT_NE(ctx.resources.getBuffer(historyBuffer), nullptr);
        *executed |= 8u;
    }
    ));

    const RDGCompileResult result = m_builder.compile(m_pool, cmdList);
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, 4u);

    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.immediateFlush();

    EXPECT_EQ(executedMask, 0xFu);
    EXPECT_EQ(CountedPassData::s_destroyCount, 4u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u) << lastFailure().data();

    ASSERT_TRUE(extractedColor.isValid());
    ASSERT_TRUE(extractedBuffer.isValid());
    EXPECT_TRUE(m_pool.getTexturePool().isExtracted(extractedColor));
    EXPECT_TRUE(m_pool.getBufferPool().isExtracted(extractedBuffer));
    EXPECT_EQ(m_pool.getTexturePool().getLastAccess(extractedColor), ResourceAccess::SRVGraphics);
    EXPECT_EQ(m_pool.getBufferPool().getLastAccess(extractedBuffer), ResourceAccess::SRVCompute);

    // Execution consumes the compiled graph: transitions are owned by the command list and payloads are gone.
    EXPECT_EQ(m_builder.getCompiledGraph().epilogueTransition, nullptr);
    EXPECT_FALSE(m_builder.execute(cmdList));
    m_builder.endGraph();
    EXPECT_EQ(CountedPassData::s_destroyCount, 4u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u) << lastFailure().data();
}

TEST_F(RDGExecuteNullTest, RejectsExecuteWithoutStageB)
{
    const RDGTextureHandle texture = m_builder.createTexture("T0", makeTextureDesc());
    static_cast<void>(m_builder.addPass<CountedPassData>(
        "Write",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [texture](RDGPassBuilder& builder, CountedPassData&) -> void
    {
        EXPECT_TRUE(builder.writeTexture(texture));
    },
        [](const RDGPassExecutionContext&, const CountedPassData&) -> void
    {
    }
    ));

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    EXPECT_FALSE(m_builder.execute(cmdList));
    ASSERT_EQ(m_builder.compile().status, RDGCompileStatus::Success);
    EXPECT_FALSE(m_builder.execute(cmdList));
}

}   // namespace gp::rdg::tests
