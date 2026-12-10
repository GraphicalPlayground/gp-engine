// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "builder/RDGBuilder.hpp"
#include "core/ClearValueBinding.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using rdg::RDGAccelStructHandle;
using rdg::RDGPassBuilder;
using rdg::RDGPassExecutionContext;
using rdg::RDGPassFlags;
using rdg::RDGPassHandle;
using rdg::RDGTextureHandle;
using rhi::resource::RayTracingAccelerationStructure;
using rhi::sync::PipelineStage;
using rhi::sync::ResourceAccess;

constexpr gp::Int32 kExtent = 16;

struct EmptyPassData
{};

/// @brief Ray-traced shadows on the null RHI behind `ValidationRHI`, with mocked acceleration structures.
/// @details No backend implements `RayTracingAccelerationStructure` yet, so the BLAS and TLAS are opaque addresses:
///          the graph only carries them through barriers (`TransitionResourceType::BVH`) and the resolver, and never
///          dereferences them. That is exactly the contract a KHR ray-tracing backend will have to honor.
class RDGRayTracingContractTest : public ::testing::Test
{
protected:
    ValidationRHIScope m_rhi{};
    alignas(64) gp::Byte m_arenaStorage[128 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGRayTracingContractTest" };
    rdg::RDGResourcePool m_pool;
    rdg::RDGBuilder m_builder;
    alignas(16) gp::Byte m_fakeStorage[2][16]{};
    RayTracingAccelerationStructure* const m_fakeBLAS{
        reinterpret_cast<RayTracingAccelerationStructure*>(m_fakeStorage[0])
    };
    RayTracingAccelerationStructure* const m_fakeTLAS{
        reinterpret_cast<RayTracingAccelerationStructure*>(m_fakeStorage[1])
    };

    RDGAccelStructHandle m_blas{};
    RDGAccelStructHandle m_tlas{};
    RDGPassHandle m_buildBLAS{};
    RDGPassHandle m_buildTLAS{};
    RDGPassHandle m_gbuffer{};
    RDGPassHandle m_traceShadows{};
    gp::UInt32 m_executedMask{ 0u };

    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        setConsoleVariable("r.RDG.AsyncCompute", "1");
        m_rhi.shutdown();
    }

    /// @brief BLAS build -> TLAS build (both async-eligible) || G-buffer, then a graphics-queue shadow ray dispatch.
    void addRayTracedShadows() noexcept
    {
        m_blas = m_builder.importExternalAccelStruct(
            "SceneBLAS", m_fakeBLAS, ResourceAccess::BVHRead, ResourceAccess::BVHRead
        );
        m_tlas = m_builder.importExternalAccelStruct(
            "SceneTLAS", m_fakeTLAS, ResourceAccess::BVHRead, ResourceAccess::BVHRead
        );
        const RDGTextureHandle gbuffer = m_builder.createTexture(
            "GBuffer",
            rhi::resource::TextureCreateDesc::create2D("GBuffer", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(
                    rhi::resource::TextureCreateFlags::RenderTargetable |
                    rhi::resource::TextureCreateFlags::ShaderResource
                )
                .setClearValue(rhi::resource::ClearValueBinding::kBlack)
        );
        const RDGTextureHandle shadowMask = m_builder.createTexture(
            "ShadowMask",
            rhi::resource::TextureCreateDesc::create2D("ShadowMask", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
        );
        const rdg::RDGUAVHandle shadowMaskUAV = m_builder.createUAV(
            shadowMask,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .asViewDesc()
        );

        const RDGAccelStructHandle blas = m_blas;
        const RDGAccelStructHandle tlas = m_tlas;
        RayTracingAccelerationStructure* const fakeBLAS = m_fakeBLAS;
        RayTracingAccelerationStructure* const fakeTLAS = m_fakeTLAS;
        gp::UInt32* const executed = &m_executedMask;

        m_buildBLAS = m_builder.addPass<EmptyPassData>(
            "BuildBLAS",
            RDGPassFlags::RayTracing | RDGPassFlags::AsyncCompute,
            [blas](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeAccelerationStructure(blas));
        },
            [blas, fakeBLAS, executed](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            EXPECT_EQ(ctx.resources.getAccelStruct(blas), fakeBLAS);
            *executed |= 1u;
        }
        );
        m_buildTLAS = m_builder.addPass<EmptyPassData>(
            "BuildTLAS",
            RDGPassFlags::RayTracing | RDGPassFlags::AsyncCompute,
            [blas, tlas](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.readAccelerationStructure(blas));
            EXPECT_TRUE(builder.writeAccelerationStructure(tlas));
        },
            [tlas, fakeTLAS, executed](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            EXPECT_EQ(ctx.resources.getAccelStruct(tlas), fakeTLAS);
            *executed |= 2u;
        }
        );
        m_gbuffer = m_builder.addPass<EmptyPassData>(
            "GBuffer",
            RDGPassFlags::Raster,
            [gbuffer](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeRenderTarget(
                0u, gbuffer, rhi::command::RenderTargetLoadAction::Clear, rhi::command::RenderTargetStoreAction::Store
            ));
        },
            [executed](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
            *executed |= 4u;
        }
        );
        m_traceShadows = m_builder.addPass<EmptyPassData>(
            "TraceShadows",
            RDGPassFlags::RayTracing | RDGPassFlags::NeverCull,
            [tlas, gbuffer, shadowMask](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.readAccelerationStructure(tlas));
            EXPECT_TRUE(builder.readTexture(gbuffer, ResourceAccess::SRVCompute));
            EXPECT_TRUE(builder.writeTexture(shadowMask, ResourceAccess::UAVCompute));
        },
            [tlas, fakeTLAS, shadowMaskUAV, executed](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            // Stands in for `dispatchRays` until the RHI exposes it.
            EXPECT_EQ(ctx.resources.getAccelStruct(tlas), fakeTLAS);
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(shadowMaskUAV), gp::math::Vector4<gp::Float32>(1.0f, 1.0f, 1.0f, 1.0f)
            );
            *executed |= 8u;
        }
        );
    }

    [[nodiscard]] const rdg::RDGPassNode& node(const RDGPassHandle pass) const noexcept
    {
        return *m_builder.getPassNode(pass);
    }

    /// @brief Finds a BVH `before -> after` entry on `bvh` among the barriers completing right before `pass`.
    /// @param[out] outPipelines Receives `(src, dst)` of the barrier that held it (`Graphics -> Graphics` in a
    /// prologue).
    [[nodiscard]] bool findBVHTransitionBefore(
        const RDGPassHandle pass,
        const RayTracingAccelerationStructure* const bvh,
        const ResourceAccess before,
        const ResourceAccess after,
        PipelineStage (&outPipelines)[2]
    ) const noexcept
    {
        const auto matches = [bvh, before, after](const rhi::sync::TransitionInfo& info) -> bool
        {
            return info.type == rhi::sync::TransitionResourceType::BVH && info.bvh == bvh &&
                   info.accessBefore == before && info.accessAfter == after;
        };
        for (const rhi::sync::TransitionInfo& info: node(pass).prologueTransitionInfos)
        {
            if (matches(info))
            {
                outPipelines[0] = node(pass).pipeline;
                outPipelines[1] = node(pass).pipeline;
                return true;
            }
        }
        const rdg::RDGCompiledGraph& graph = m_builder.getCompiledGraph();
        for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
        {
            const rdg::RDGSplitTransition& split = graph.splitTransitions[i];
            if (split.endBeforeOrder != node(pass).compiledOrder)
            {
                continue;
            }
            for (const rhi::sync::TransitionInfo& info: split.infos)
            {
                if (matches(info))
                {
                    outPipelines[0] = split.srcPipeline;
                    outPipelines[1] = split.dstPipeline;
                    return true;
                }
            }
        }
        return false;
    }

    /// @brief Checks that no direct dependency links `lhs` and `rhs` in either direction.
    [[nodiscard]] bool areIndependent(const RDGPassHandle lhs, const RDGPassHandle rhs) const noexcept
    {
        return !m_builder.getPassDependents(lhs).contains(rhs.getIndex()) &&
               !m_builder.getPassDependents(rhs).contains(lhs.getIndex());
    }
};

}   // namespace

TEST_F(RDGRayTracingContractTest, BuildToTraceSynthesizesBVHBarriersAndExecutesUnderValidation)
{
    setConsoleVariable("r.RDG.AsyncCompute", "0");
    addRayTracedShadows();

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rdg::RDGCompileResult result = m_builder.compile(m_pool, cmdList);
    ASSERT_EQ(result.status, rdg::RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, 4u);
    EXPECT_EQ(result.asyncComputePassCount, 0u);

    PipelineStage pipelines[2]{};
    // Each build first claims its structure for writing...
    EXPECT_TRUE(
        findBVHTransitionBefore(m_buildBLAS, m_fakeBLAS, ResourceAccess::BVHRead, ResourceAccess::BVHWrite, pipelines)
    );
    EXPECT_TRUE(
        findBVHTransitionBefore(m_buildTLAS, m_fakeTLAS, ResourceAccess::BVHRead, ResourceAccess::BVHWrite, pipelines)
    );
    // ...and every consumer waits for the build it reads: BLAS -> TLAS build, TLAS -> ray dispatch.
    EXPECT_TRUE(
        findBVHTransitionBefore(m_buildTLAS, m_fakeBLAS, ResourceAccess::BVHWrite, ResourceAccess::BVHRead, pipelines)
    );
    EXPECT_TRUE(findBVHTransitionBefore(
        m_traceShadows, m_fakeTLAS, ResourceAccess::BVHWrite, ResourceAccess::BVHRead, pipelines
    ));

    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.immediateFlush();
    EXPECT_EQ(m_executedMask, 0xFu);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGRayTracingContractTest, AsyncTLASBuildOverlapsGraphicsAndJoinsBeforeTrace)
{
    // The null RHI has no compute queue: advertise one so the async schedule is compiled (not executed) here.
    rhi::getRHIGlobals().supportsAsyncCompute = true;
    setConsoleVariable("r.RDG.AsyncCompute", "1");
    addRayTracedShadows();

    const rdg::RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, rdg::RDGCompileStatus::Success);
    EXPECT_EQ(result.asyncComputePassCount, 2u);
    EXPECT_EQ(node(m_buildBLAS).pipeline, PipelineStage::AsyncCompute);
    EXPECT_EQ(node(m_buildTLAS).pipeline, PipelineStage::AsyncCompute);
    EXPECT_EQ(node(m_gbuffer).pipeline, PipelineStage::Graphics);
    EXPECT_EQ(node(m_traceShadows).pipeline, PipelineStage::Graphics);

    // Overlap window: the G-buffer neither waits for nor blocks the acceleration-structure builds.
    EXPECT_TRUE(areIndependent(m_gbuffer, m_buildBLAS));
    EXPECT_TRUE(areIndependent(m_gbuffer, m_buildTLAS));

    // Join: the TLAS hand-off from the async queue to the graphics ray dispatch is a cross-queue split barrier.
    PipelineStage pipelines[2]{};
    ASSERT_TRUE(findBVHTransitionBefore(
        m_traceShadows, m_fakeTLAS, ResourceAccess::BVHWrite, ResourceAccess::BVHRead, pipelines
    ));
    EXPECT_EQ(pipelines[0], PipelineStage::AsyncCompute);
    EXPECT_EQ(pipelines[1], PipelineStage::Graphics);

    // Inside the async queue the BLAS -> TLAS dependency stays a same-queue barrier.
    ASSERT_TRUE(
        findBVHTransitionBefore(m_buildTLAS, m_fakeBLAS, ResourceAccess::BVHWrite, ResourceAccess::BVHRead, pipelines)
    );
    EXPECT_EQ(pipelines[0], PipelineStage::AsyncCompute);
    EXPECT_EQ(pipelines[1], PipelineStage::AsyncCompute);
}

}   // namespace gp::renderer::tests
