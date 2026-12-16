// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file InstanceCullingPasses.cpp
/// @brief Two-pass instance culling (`InstanceCull.hlsl`): the indirect draw buffers, `InstanceCull` (Pass 1, previous
///        frame's Hi-Z) and `InstanceCullPass2` (disocclusion against this frame's Pass-1 Hi-Z).

#include "culling/InstanceCullingPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandTypes.hpp"
#include "culling/CullingViewSetup.hpp"
#include "culling/InstanceCulling.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"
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
GP_SRV_BUFFER(gSpatialHashCandidates)
GP_SRV_BUFFER(gSpatialHashCandidateCount)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `SpatialHashCull.hlsl` (16 bytes).
struct alignas(16) SpatialHashCullGlobals
{
    gp::UInt32 spatialHashParams[4]{};   ///< x: blockCount, y: volumeCount, z: unhashedCount, w: maxCandidateCount.
};

static_assert(sizeof(SpatialHashCullGlobals) == 16u, "SpatialHashCullGlobals must be 16 bytes.");

/// @brief Shader parameters of `SpatialHashCull.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(SpatialHashCullParams)
GP_CONSTANTS(SpatialHashCullGlobals, globals)
GP_SRV_BUFFER(gCullingVolumes)
GP_SRV_BUFFER(gCellBlocks)
GP_SRV_BUFFER(gCellHeaders)
GP_SRV_BUFFER(gCellItemChunks)
GP_SRV_BUFFER(gInstanceIdList)
GP_SRV_BUFFER(gUnhashedInstances)
GP_UAV_BUFFER(gOutCandidateInstances)
GP_UAV_BUFFER(gOutCandidateCount)
GP_UAV_BUFFER(gOutCandidateMask)
GP_END_SHADER_PARAMS()

/// @brief Pass data for uploading culling volumes and clearing `SpatialHash.CandidateCount` and `CandidateMask`.
struct SpatialHashPreparePassData
{
    static constexpr gp::UInt32 kMaxInlineVolumes = 16u;

    RDGBufferHandle volumesBuffer{};
    RDGUAVHandle candidateCountUav{};
    RDGUAVHandle candidateMaskUav{};
    rendercore::SpatialHashCullingVolumeGpu volumes[kMaxInlineVolumes]{};
    gp::UInt32 volumeCount{ 0u };
};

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
    const bool useCandidates = isPass1 && desc.useSpatialHashCandidates && desc.spatialHash != nullptr &&
                               desc.spatialHash->isEnabled && desc.spatialHash->candidateInstances.isValid() &&
                               desc.spatialHash->candidateCount.isValid();
    if (useCandidates)
    {
        cull.globals.hzbSize[3] = 2.0f;
        cull.gSpatialHashCandidates = builder.createSRV(
            desc.spatialHash->candidateInstances,
            makeStructuredBufferSRVDesc(kUIntStride, desc.spatialHash->candidateCapacity)
        );
        cull.gSpatialHashCandidateCount =
            builder.createSRV(desc.spatialHash->candidateCount, makeStructuredBufferSRVDesc(kUIntStride, 1u));
    }
    else if (culling.getGpuScene(GpuSceneBuffer::InstanceData).isValid())
    {
        // Bind existing read-only scene buffer as an unused SRV placeholder when spatial-hash seeding is off.
        const RDGBufferHandle dummyBuf = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        cull.gSpatialHashCandidates = builder.createSRV(dummyBuf, makeStructuredBufferSRVDesc(kUIntStride, 1u));
        cull.gSpatialHashCandidateCount = builder.createSRV(dummyBuf, makeStructuredBufferSRVDesc(kUIntStride, 1u));
    }

    const gp::UInt32 dispatchItems = useCandidates ? desc.spatialHash->candidateCapacity : drawCount;
    const gp::rdg::RDGGroupCount groups{
        (dispatchItems > 0u) ? getGroupCount(dispatchItems, kInstanceCullGroupSize) : 0u, 1u, 1u
    };
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        isPass1 ? "InstanceCull" : "InstanceCullPass2",
        cull,
        desc.shader,
        groups,
        isPass1 ? RDGPassFlags::AsyncCompute : RDGPassFlags::None
    ));
}

void addSpatialHashCullPass(
    gp::rdg::RDGBuilder& builder,
    const SpatialHashFrameData& spatialHash,
    const gp::rdg::RDGComputeShader& shader,
    const gp::ConstVectorView<rendercore::SpatialHashCullingVolumeGpu> volumes
) noexcept
{
    if (!spatialHash.isEnabled || !spatialHash.cellBlockBuffer.isValid() || !spatialHash.candidateInstances.isValid() ||
        !spatialHash.candidateCount.isValid())
    {
        return;
    }

    const gp::UInt32 clampedVolumes =
        gp::math::min(static_cast<gp::UInt32>(volumes.size()), SpatialHashPreparePassData::kMaxInlineVolumes);
    const gp::UInt32 volumeBufferCount = gp::math::max(clampedVolumes, 1u);
    constexpr gp::UInt32 kVolumeStride = static_cast<gp::UInt32>(sizeof(rendercore::SpatialHashCullingVolumeGpu));
    const RDGBufferHandle volumesBuffer = builder.createBuffer(
        "SpatialHash.CullingVolumes",
        gp::rhi::resource::BufferCreateDesc::create(
            "SpatialHash.CullingVolumes",
            volumeBufferCount * kVolumeStride,
            kVolumeStride,
            gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::ShaderResource |
                gp::rhi::resource::BufferUsageFlags::StructuredBuffer
        )
    );

    const RDGBufferHandle candidateCountHandle = spatialHash.candidateCount;
    const RDGBufferHandle candidateMaskHandle = spatialHash.candidateMask;
    const gp::UInt32 candidateMaskWords = spatialHash.candidateMaskWordCount;
    static_cast<void>(builder.addPass<SpatialHashPreparePassData>(
        "SpatialHashPrepare",
        RDGPassFlags::Compute,
        [volumesBuffer, candidateCountHandle, candidateMaskHandle, candidateMaskWords, volumes, clampedVolumes](
            RDGPassBuilder& passBuilder, SpatialHashPreparePassData& passData
        ) -> void
    {
        passData.volumesBuffer = volumesBuffer;
        passData.volumeCount = clampedVolumes;
        for (gp::UInt32 i = 0u; i < clampedVolumes; ++i)
        {
            passData.volumes[i] = volumes[i];
        }
        static_cast<void>(passBuilder.writeBuffer(volumesBuffer, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(candidateCountHandle, ResourceAccess::UAVCompute));
        passData.candidateCountUav =
            passBuilder.createUAV(candidateCountHandle, makeStructuredBufferUAVDesc(kUIntStride, 1u));
        static_cast<void>(passBuilder.writeBuffer(candidateMaskHandle, ResourceAccess::UAVCompute));
        passData.candidateMaskUav =
            passBuilder.createUAV(candidateMaskHandle, makeStructuredBufferUAVDesc(kUIntStride, candidateMaskWords));
    },
        [](const RDGPassExecutionContext& ctx, const SpatialHashPreparePassData& passData) -> void
    {
        if (passData.volumeCount > 0u)
        {
            gp::rhi::resource::Buffer* const buf = ctx.resources.getBuffer(passData.volumesBuffer);
            if (buf != nullptr)
            {
                const gp::UInt32 byteCount = passData.volumeCount * kVolumeStride;
                void* const mapped =
                    ctx.cmdList.lockBuffer(buf, 0u, byteCount, gp::rhi::resource::ResourceLockMode::WriteOnly);
                if (mapped != nullptr)
                {
                    gp::memory::copyMemory(mapped, passData.volumes, byteCount);
                    ctx.cmdList.unlockBuffer(buf);
                }
            }
        }
        ctx.cmdList.clearUAVUint(
            ctx.resources.getUAV(passData.candidateCountUav), gp::rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u }
        );
        ctx.cmdList.clearUAVUint(
            ctx.resources.getUAV(passData.candidateMaskUav), gp::rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u }
        );
    }
    ));

    SpatialHashCullParams params{};
    params.globals.spatialHashParams[0] = spatialHash.blockCount;
    params.globals.spatialHashParams[1] = clampedVolumes;
    params.globals.spatialHashParams[2] = spatialHash.unhashedInstanceCount;
    params.globals.spatialHashParams[3] = spatialHash.candidateCapacity;
    params.gCullingVolumes =
        builder.createSRV(volumesBuffer, makeStructuredBufferSRVDesc(kVolumeStride, volumeBufferCount));
    params.gCellBlocks = builder.createSRV(
        spatialHash.cellBlockBuffer,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::SpatialHashCellBlockGpu)),
            gp::math::max(spatialHash.blockCount, 1u)
        )
    );
    params.gCellHeaders = builder.createSRV(
        spatialHash.cellHeaderBuffer,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::SpatialHashCellHeaderGpu)),
            gp::math::max(spatialHash.cellHeaderCount, 1u)
        )
    );
    params.gCellItemChunks = builder.createSRV(
        spatialHash.cellItemChunkBuffer,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::SpatialHashItemChunkGpu)),
            gp::math::max(spatialHash.itemChunkCount, 1u)
        )
    );
    params.gInstanceIdList = builder.createSRV(
        spatialHash.instanceIdListBuffer,
        makeStructuredBufferSRVDesc(kUIntStride, gp::math::max(spatialHash.instanceIdCount, 1u))
    );
    params.gUnhashedInstances = builder.createSRV(
        spatialHash.unhashedInstanceBuffer,
        makeStructuredBufferSRVDesc(kUIntStride, gp::math::max(spatialHash.unhashedInstanceCount, 1u))
    );
    params.gOutCandidateInstances = builder.createUAV(
        spatialHash.candidateInstances, makeStructuredBufferUAVDesc(kUIntStride, spatialHash.candidateCapacity)
    );
    params.gOutCandidateCount =
        builder.createUAV(spatialHash.candidateCount, makeStructuredBufferUAVDesc(kUIntStride, 1u));
    params.gOutCandidateMask = builder.createUAV(
        spatialHash.candidateMask, makeStructuredBufferUAVDesc(kUIntStride, spatialHash.candidateMaskWordCount)
    );

    const gp::UInt32 workItems = spatialHash.blockCount + spatialHash.unhashedInstanceCount;
    const gp::rdg::RDGGroupCount groups{ (workItems > 0u) ? getGroupCount(workItems, kInstanceCullGroupSize) : 0u,
                                         1u,
                                         1u };
    static_cast<void>(
        gp::rdg::addComputePass(builder, "SpatialHashCull", params, shader, groups, RDGPassFlags::AsyncCompute)
    );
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
