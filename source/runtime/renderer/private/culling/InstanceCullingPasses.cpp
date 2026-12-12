// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file InstanceCullingPasses.cpp
/// @brief Two-pass instance culling (`InstanceCull.hlsl`): the indirect draw buffers, `InstanceCull` (Pass 1, previous
///        frame's Hi-Z) and `InstanceCullPass2` (disocclusion against this frame's Pass-1 Hi-Z).

#include "culling/InstanceCullingPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandTypes.hpp"
#include "culling/CullingViewSetup.hpp"
#include "culling/InstanceCulling.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"

namespace gp::renderer::deferred
{

namespace
{

static_assert(
    DeferredRenderer::kShadowCascadeCount == kDirectionalShadowCascadeCount,
    "InstanceCullGlobals holds one matrix per deferred shadow cascade."
);

constexpr gp::UInt32 kIndirectArgStride =
    static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
constexpr gp::UInt32 kUIntStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));

/// @brief Views culled by Pass 1: the main view, then every shadow cascade.
constexpr gp::UInt32 kCullViewCount = 1u + DeferredRenderer::kShadowCascadeCount;

/// @brief Shader parameters of `InstanceCull.hlsl` (Pass 1 and Pass 2).
GP_BEGIN_SHADER_PARAMS(InstanceCullParams)
GP_CONSTANTS(InstanceCullGlobals, globals)
GP_TEXTURE(gHZB)
GP_SAMPLER(gPointClampSampler)
GP_UAV_BUFFER(gIndirectArgs)
GP_SRV_BUFFER(gInstanceBounds)
GP_SRV_BUFFER(gInstanceData)
GP_UAV_BUFFER(gIndirectCounts)
GP_UAV_BUFFER(gPass1OccludedIndices)
GP_UAV_BUFFER(gPass1OccludedCount)
GP_UAV_BUFFER(gDisoccludedIndirectArgs)
GP_END_SHADER_PARAMS()

/// @brief Creates the views of `InstanceCull.hlsl` that both culling passes share.
/// @param[in,out] builder Graph builder.
/// @param[in] culling Frame culling resources.
/// @param[out] outParams Receives every resource member; the scene SRVs stay null without a GPU Scene.
/// @return Instances to cull: `culling.instanceCount`, or 0 when the GPU Scene buffers are missing.
[[nodiscard]] gp::UInt32 makeInstanceCullViews(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, InstanceCullParams& outParams
) noexcept
{
    const gp::UInt32 indirectArgCount = kCullViewCount * culling.indirectViewStride;
    outParams.gIndirectArgs =
        builder.createUAV(culling.indirectDrawArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, indirectArgCount));
    outParams.gIndirectCounts = builder.createUAV(
        culling.indirectDrawCounts, makeStructuredBufferUAVDesc(kUIntStride, kIndirectCountSlotCount)
    );
    outParams.gPass1OccludedIndices = builder.createUAV(
        culling.pass1OccludedIndices, makeStructuredBufferUAVDesc(kUIntStride, culling.indirectViewStride)
    );
    outParams.gPass1OccludedCount =
        builder.createUAV(culling.pass1OccludedCount, makeStructuredBufferUAVDesc(kUIntStride, 1u));
    outParams.gDisoccludedIndirectArgs = builder.createUAV(
        culling.disoccludedIndirectArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, culling.indirectViewStride)
    );
    const RDGBufferHandle bounds = culling.getGpuScene(GpuSceneBuffer::Bounds);
    const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
    if (!bounds.isValid() || !instanceData.isValid())
    {
        return 0u;
    }
    outParams.gInstanceBounds = builder.createSRV(
        bounds, makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::Bounds), culling.gpuSceneCapacity)
    );
    outParams.gInstanceData = builder.createSRV(
        instanceData,
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
    );
    return culling.instanceCount;
}

}   // namespace

void createInstanceCullingBuffers(
    gp::rdg::RDGBuilder& builder, const gp::UInt32 instanceCount, CullingData& outCulling
) noexcept
{
    const gp::UInt32 indirectViewStride = (instanceCount > 0u) ? instanceCount : 1u;
    outCulling.instanceCount = instanceCount;
    outCulling.indirectViewStride = indirectViewStride;
    outCulling.indirectDrawArgs = builder.createBuffer(
        "IndirectDrawArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "IndirectDrawArgs",
            kCullViewCount * indirectViewStride * kIndirectArgStride,
            kIndirectArgStride,
            kIndirectRW
        )
    );
    outCulling.indirectDrawCounts = builder.createBuffer(
        "IndirectDrawCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "IndirectDrawCounts",
            kIndirectCountSlotCount * kUIntStride,
            kUIntStride,
            gp::rhi::resource::BufferUsageFlags::Static | kIndirectRW
        )
    );
    outCulling.disoccludedIndirectArgs = builder.createBuffer(
        "DisoccludedIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "DisoccludedIndirectArgs", indirectViewStride * kIndirectArgStride, kIndirectArgStride, kIndirectRW
        )
    );
    outCulling.pass1OccludedIndices = builder.createBuffer(
        "Pass1OccludedIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "Pass1OccludedIndices", indirectViewStride * kUIntStride, kUIntStride, kStructuredRW
        )
    );
    outCulling.pass1OccludedCount = builder.createBuffer(
        "Pass1OccludedCount",
        gp::rhi::resource::BufferCreateDesc::create(
            "Pass1OccludedCount", kUIntStride, kUIntStride, gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW
        )
    );
}

void addInstanceCullPass(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const InstanceCullPassDesc& desc
) noexcept
{
    InstanceCullParams cull{};
    const gp::UInt32 sceneInstanceCount = makeInstanceCullViews(builder, culling, cull);
    const gp::UInt32 drawCount = desc.hasView ? sceneInstanceCount : 0u;
    cull.globals = makeInstanceCullGlobals(
        desc.view, drawCount, desc.enableFrustum, desc.enableHzb, culling.indirectViewStride, desc.pass
    );
    if (desc.cascadeViewProj != nullptr)
    {
        for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
        {
            rendercore::toGpuColumnMajor(desc.cascadeViewProj[c], cull.globals.cascadeViewProj[c]);
        }
    }
    cull.gHZB = desc.hzb;
    cull.gPointClampSampler = desc.pointClampSampler;

    const bool isPass1 = desc.pass == CullPass::Pass1;
    const gp::rdg::RDGGroupCount groups{ (drawCount > 0u) ? getGroupCount(drawCount, kInstanceCullGroupSize) : 0u,
                                         1u,
                                         1u };
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        isPass1 ? "InstanceCull" : "InstanceCullPass2",
        cull,
        desc.shader,
        groups,
        isPass1 ? RDGPassFlags::AsyncCompute : RDGPassFlags::None
    ));
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addInstanceCullPass2(
    gp::rdg::RDGBuilder& builder, DeferredRenderer& renderer, const RDGTextureHandle hzbPass1
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const ShadedView* const shadedView = viewData.view;
    const bool hasView = shadedView != nullptr;

    // Pass 2 re-tests against this frame's live camera Hi-Z; its frustum planes stay unused.
    const math::Matrix4x4F liveViewProj = hasView ? shadedView->viewProjection : math::Matrix4x4F{};
    InstanceCullPassDesc desc{};
    desc.shader = gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                             viewData.resources.pipelines,
                                             settings.shaders.instanceCullCS,
                                             renderer.m_instanceCullPipeline };
    desc.pointClampSampler = renderer.m_clampPointSampler.get();
    desc.view = makeMainCullingView(viewData, liveViewProj, liveViewProj);
    desc.hzb = hzbPass1;
    desc.hasView = hasView;
    desc.enableFrustum = settings.enableGPUCulling;
    desc.enableHzb = settings.enableGPUCulling && settings.enableHZBOcclusion && hasView;
    desc.pass = CullPass::Pass2;
    addInstanceCullPass(builder, builder.getBlackboard().get<CullingData>(), desc);
}

}   // namespace gp::renderer
