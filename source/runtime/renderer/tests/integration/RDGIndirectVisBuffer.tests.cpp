// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ClearValueBinding.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/RDGResources.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using rdg::RDGBufferHandle;
using rdg::RDGPassBuilder;
using rdg::RDGPassExecutionContext;
using rdg::RDGPassFlags;
using rdg::RDGPassHandle;
using rdg::RDGTextureHandle;
using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;

constexpr gp::Int32 kExtent = 16;

/// @brief The argument buffer holds one draw record followed by one dispatch record.
constexpr gp::UInt32 kDrawArgsOffset = 0u;
constexpr gp::UInt32 kDispatchArgsOffset = static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndirectParameters));
constexpr gp::UInt32 kArgsSize =
    kDispatchArgsOffset + static_cast<gp::UInt32>(sizeof(rhi::command::DispatchIndirectParameters));

struct EmptyPassData
{};

[[nodiscard]] rhi::resource::TextureDesc makeDepthDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("SceneDepth", kExtent, kExtent, rhi::PixelFormat::D32_Float)
        .setFlags(
            rhi::resource::TextureCreateFlags::DepthStencilTargetable |
            rhi::resource::TextureCreateFlags::ShaderResource
        )
        .setClearValue(rhi::resource::ClearValueBinding::kDepthOne);
}

[[nodiscard]] rhi::resource::TextureDesc makeColorDesc(const char* const name, const rhi::PixelFormat format) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(name, kExtent, kExtent, format)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        )
        .setClearValue(rhi::resource::ClearValueBinding::kBlack);
}

/// @brief GPU-driven frame on the null RHI behind `ValidationRHI`; pipelines come from the persistent PSO cache.
class RDGIndirectVisBufferTest : public ::testing::Test
{
protected:
    ValidationRHIScope m_rhi{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGIndirectVisBufferTest" };
    rdg::RDGResourcePool m_pool;
    rdg::RDGBuilder m_builder;
    rdg::RuntimeShaderRegistry m_shaders{};
    rdg::RuntimePSOCache m_pipelines{ m_shaders };
    rdg::PipelineHandle m_cullPipeline{};
    rdg::PipelineHandle m_visBufferPipeline{};
    rdg::PipelineHandle m_materialPipeline{};
    gp::UInt64 m_frameIndex{ 0u };

    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        const rdg::ShaderAssetHandle cull = m_shaders.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, {});
        const rdg::ShaderAssetHandle material =
            m_shaders.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, {});
        const rdg::ShaderAssetHandle visVS = m_shaders.registerShader(rhi::shader::ShaderFrequency::Vertex, {}, {}, {});
        const rdg::ShaderAssetHandle visPS = m_shaders.registerShader(rhi::shader::ShaderFrequency::Pixel, {}, {}, {});
        m_cullPipeline = m_pipelines.registerComputePipeline(cull);
        m_materialPipeline = m_pipelines.registerComputePipeline(material);
        m_visBufferPipeline = m_pipelines.registerGraphicsPipeline({}, visVS, visPS);

        m_pool.beginFrame(m_frameIndex);
        m_builder.beginGraph(m_arena, m_frameIndex);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        m_pipelines.reset();
        m_shaders.reset();
        m_rhi.shutdown();
    }

    void advanceFrame() noexcept
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_arena.reset();
        ++m_frameIndex;
        m_pool.beginFrame(m_frameIndex);
        m_builder.beginGraph(m_arena, m_frameIndex);
    }

    /// @brief Builds this frame's Hi-Z from `depth` and queues it for extraction into `outHZB`.
    void addBuildHZB(const RDGTextureHandle depth, rdg::RDGPooledTextureHandle* const outHZB) noexcept
    {
        const RDGTextureHandle hzb =
            m_builder.createTexture("HZB", makeColorDesc("HZB", rhi::PixelFormat::R16G16B16A16_Float));
        const rdg::RDGUAVHandle hzbUAV = m_builder.createUAV(
            hzb,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .asViewDesc()
        );
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            "BuildHZB",
            RDGPassFlags::Compute,
            [depth, hzb](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.readTexture(depth, ResourceAccess::SRVCompute));
            EXPECT_TRUE(builder.writeTexture(hzb, ResourceAccess::UAVCompute));
        },
            [hzbUAV](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(hzbUAV), gp::math::Vector4<gp::Float32>(1.0f, 1.0f, 1.0f, 1.0f)
            );
        }
        ));
        m_builder.queueTextureExtraction(hzb, outHZB, ResourceAccess::SRVCompute);
    }

    /// @brief Finds `before -> after` on `resource` in the barriers that complete right before `pass` runs.
    [[nodiscard]] bool hasTransitionBefore(
        const RDGPassHandle pass,
        const rhi::resource::Resource* const resource,
        const ResourceAccess before,
        const ResourceAccess after
    ) const noexcept
    {
        const rdg::RDGPassNode* const node = m_builder.getPassNode(pass);
        const auto matches = [resource, before, after](const rhi::sync::TransitionInfo& info) -> bool
        {
            return info.resource == resource && info.accessBefore == before && info.accessAfter == after;
        };
        for (const rhi::sync::TransitionInfo& info: node->prologueTransitionInfos)
        {
            if (matches(info))
            {
                return true;
            }
        }
        const rdg::RDGCompiledGraph& graph = m_builder.getCompiledGraph();
        for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
        {
            if (graph.splitTransitions[i].endBeforeOrder != node->compiledOrder)
            {
                continue;
            }
            for (const rhi::sync::TransitionInfo& info: graph.splitTransitions[i].infos)
            {
                if (matches(info))
                {
                    return true;
                }
            }
        }
        return false;
    }
};

}   // namespace

TEST_F(RDGIndirectVisBufferTest, HZBFromLastFrameDrivesComputeCullAndIndirectDrawAndDispatch)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rdg::RDGRenderTargetPool& texturePool = m_pool.getTexturePool();

    // Frame N-1: depth pre-pass, then Hi-Z, extracted for the next frame.
    rdg::RDGPooledTextureHandle previousHZB{};
    {
        const RDGTextureHandle depth = m_builder.createTexture("SceneDepth", makeDepthDesc());
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            "DepthPrePass",
            RDGPassFlags::Raster,
            [depth](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeDepthStencil(
                depth,
                RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::Store,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
            ));
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        ));
        addBuildHZB(depth, &previousHZB);
        ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, rdg::RDGCompileStatus::Success);
        ASSERT_TRUE(m_builder.execute(cmdList));
        cmdList.immediateFlush();
    }
    ASSERT_TRUE(previousHZB.isValid());
    ASSERT_TRUE(texturePool.isExtracted(previousHZB));
    EXPECT_EQ(texturePool.getLastAccess(previousHZB), ResourceAccess::SRVCompute);
    rhi::resource::Texture* const previousHZBTexture = texturePool.resolve(previousHZB);
    ASSERT_NE(previousHZBTexture, nullptr);

    // Frame N: cull against last frame's Hi-Z, draw and shade indirectly, then build this frame's Hi-Z.
    advanceFrame();
    const RDGTextureHandle prevHZB = m_builder.importExternalTexture(
        "PrevHZB", previousHZBTexture, texturePool.getLastAccess(previousHZB), ResourceAccess::SRVCompute
    );
    const RDGBufferHandle args = m_builder.createBuffer(
        "IndirectArgs",
        rhi::resource::BufferCreateDesc::create(
            "IndirectArgs",
            kArgsSize,
            4u,
            rhi::resource::BufferUsageFlags::DrawIndirect | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ByteAddressBuffer
        )
    );
    const RDGTextureHandle depth = m_builder.createTexture("SceneDepth", makeDepthDesc());
    const RDGTextureHandle visBuffer =
        m_builder.createTexture("VisBuffer", makeColorDesc("VisBuffer", rhi::PixelFormat::R8G8B8A8_UNorm));
    const RDGTextureHandle sceneColor =
        m_builder.createTexture("SceneColor", makeColorDesc("SceneColor", rhi::PixelFormat::R16G16B16A16_Float));
    rdg::RDGPooledTextureHandle extractedSceneColor{};
    m_builder.queueTextureExtraction(sceneColor, &extractedSceneColor, ResourceAccess::SRVGraphics);

    rhi::pipeline::ComputePipelineState* const cullPSO = m_pipelines.resolveComputePipeline(m_cullPipeline);
    rhi::pipeline::GraphicsPipelineState* const visPSO = m_pipelines.resolveGraphicsPipeline(m_visBufferPipeline);
    rhi::pipeline::ComputePipelineState* const materialPSO = m_pipelines.resolveComputePipeline(m_materialPipeline);
    ASSERT_NE(cullPSO, nullptr);
    ASSERT_NE(visPSO, nullptr);
    ASSERT_NE(materialPSO, nullptr);

    gp::UInt32 indirectCommandCount = 0u;
    gp::UInt32* const indirectCommands = &indirectCommandCount;
    const RDGPassHandle cull = m_builder.addPass<EmptyPassData>(
        "InstanceCull",
        RDGPassFlags::Compute,
        [prevHZB, args](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(prevHZB, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.writeBuffer(args, ResourceAccess::UAVCompute));
    },
        [cullPSO](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.setComputePipelineState(cullPSO);
        ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    );
    const RDGPassHandle visibility = m_builder.addPass<EmptyPassData>(
        "VisBuffer",
        RDGPassFlags::Raster,
        [args, depth, visBuffer](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.useIndirectArgsBuffer(args));
        EXPECT_TRUE(
            builder.writeRenderTarget(0u, visBuffer, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        EXPECT_TRUE(builder.writeDepthStencil(
            depth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
    },
        [visPSO, args, indirectCommands](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.setGraphicsPipelineState(visPSO);
        ctx.cmdList.drawPrimitiveIndirect(ctx.resources.getBuffer(args), kDrawArgsOffset);
        ++*indirectCommands;
    }
    );
    const RDGPassHandle material = m_builder.addPass<EmptyPassData>(
        "MaterialResolve",
        RDGPassFlags::Compute,
        [args, visBuffer, sceneColor](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.useIndirectArgsBuffer(args));
        EXPECT_TRUE(builder.readTexture(visBuffer, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.writeTexture(sceneColor, ResourceAccess::UAVCompute));
    },
        [materialPSO, args, indirectCommands](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.setComputePipelineState(materialPSO);
        ctx.cmdList.dispatchIndirectComputeShader(ctx.resources.getBuffer(args), kDispatchArgsOffset);
        ++*indirectCommands;
    }
    );
    rdg::RDGPooledTextureHandle currentHZB{};
    addBuildHZB(depth, &currentHZB);

    const rdg::RDGCompileResult result = m_builder.compile(m_pool, cmdList);
    ASSERT_EQ(result.status, rdg::RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, 4u);

    // Last frame's Hi-Z is the same physical texture, already in the state the cull reads it in.
    EXPECT_EQ(m_builder.getTextureNode(prevHZB)->physicalTexture, previousHZBTexture);
    for (const rhi::sync::TransitionInfo& info: m_builder.getPassNode(cull)->prologueTransitionInfos)
    {
        EXPECT_NE(info.resource, previousHZBTexture) << "Last frame's Hi-Z needs no barrier.";
    }

    // The cull's UAV write becomes indirect arguments before the first indirect consumer, once for both consumers.
    rhi::resource::Buffer* const argsBuffer = m_builder.getBufferNode(args)->physicalBuffer;
    ASSERT_NE(argsBuffer, nullptr);
    EXPECT_TRUE(hasTransitionBefore(visibility, argsBuffer, ResourceAccess::UAVCompute, ResourceAccess::IndirectArgs));
    EXPECT_FALSE(hasTransitionBefore(material, argsBuffer, ResourceAccess::UAVCompute, ResourceAccess::IndirectArgs));

    // `ValidationRHI` asserts the argument buffer is in `IndirectArgs` on every indirect draw and dispatch.
    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.immediateFlush();
    EXPECT_EQ(indirectCommandCount, 2u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();

    // History rotates: the new Hi-Z is a different texture, and releasing the old one leaves only this frame's.
    ASSERT_TRUE(currentHZB.isValid());
    EXPECT_NE(texturePool.resolve(currentHZB), previousHZBTexture);
    const gp::UInt32 extractedBeforeRelease = texturePool.getExtractedCount();
    EXPECT_TRUE(texturePool.releaseExtracted(previousHZB));
    EXPECT_EQ(texturePool.getExtractedCount(), extractedBeforeRelease - 1u);
    EXPECT_TRUE(texturePool.isExtracted(currentHZB));
}

TEST_F(RDGIndirectVisBufferTest, ArgumentsReadAsShaderResourceAreRejectedByValidation)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const RDGBufferHandle args = m_builder.createBuffer(
        "IndirectArgs",
        rhi::resource::BufferCreateDesc::create(
            "IndirectArgs",
            kArgsSize,
            4u,
            rhi::resource::BufferUsageFlags::DrawIndirect | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ByteAddressBuffer | rhi::resource::BufferUsageFlags::ShaderResource
        )
    );
    rhi::pipeline::ComputePipelineState* const materialPSO = m_pipelines.resolveComputePipeline(m_materialPipeline);
    ASSERT_NE(materialPSO, nullptr);
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "WriteArgs",
        RDGPassFlags::Compute,
        [args](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(args, ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));
    // Wrong declaration: the graph transitions the buffer to an SRV, not to indirect arguments.
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "MisdeclaredDispatch",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [args](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readBuffer(args, ResourceAccess::SRVCompute));
    },
        [materialPSO, args](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.setComputePipelineState(materialPSO);
        ctx.cmdList.dispatchIndirectComputeShader(ctx.resources.getBuffer(args), kDispatchArgsOffset);
    }
    ));

    ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, rdg::RDGCompileStatus::Success);
    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.immediateFlush();
    EXPECT_GT(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
