// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file CullingPasses.cpp
/// @brief GPU-driven culling stage: `SceneUpload` + `SceneScatterUpload` (the GPU Scene's changed instances, written
///        into the persistent buffers every geometry pass reads), `InstanceCull`
///        (frustum + previous-frame Hi-Z occlusion -> indirect draw arguments) and `BuildHZB` (this frame's Hi-Z
///        pyramid, extracted for the next frame's `InstanceCull`).
/// @details Two stages share this TU because they share one cross-frame resource: `BuildHZB` must follow the depth
///          pre-pass, while `InstanceCull` must precede every raster pass, so they are registered on either side of
///          the geometry stage.

#include "commands/CommandList.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ResourceEnums.hpp"
#include "DeferredRendererInternal.hpp"
#include "RDGBuilder.hpp"
#include "RDGHost.hpp"
#include "RDGResourcePool.hpp"
#include "RDGResourceResolver.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/Texture.hpp"
#include "scene/RenderScene.hpp"   // IWYU pragma: keep
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include <cmath>
#include <cstring>

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `BuildHZB.hlsl`.
struct BuildHZBGlobals
{
    gp::Float32 sourceSize[4];
};

/// @brief `$Globals` of `InstanceCull.hlsl`.
struct InstanceCullGlobals
{
    gp::Float32 prevViewProj[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 frustumPlanes[6][4];
    gp::Float32 cullParams[4];
    gp::Float32 hzbSize[4];
};

/// @brief `$Globals` of `SceneScatterUpload.hlsl`.
struct SceneScatterUploadGlobals
{
    gp::UInt32 scatterParams[4];   ///< x: record count.
};

/// @brief Pass data of the GPU Scene + material table upload and indirect draw-count clear.
struct SceneUploadPassData
{
    GpuScene* scene{ nullptr };
    RDGBufferHandle upload{};
    RDGBufferHandle materialTable{};
    RDGBufferHandle indirectCounts{};
    gp::UInt32 recordCount{ 0u };
    gp::UInt32 materialCount{ 0u };
};

/// @brief Pass data of the GPU Scene scatter.
struct SceneScatterUploadPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGSRVHandle records{};
    RDGUAVHandle targets[static_cast<gp::UInt32>(GpuSceneBuffer::Count)]{};
    gp::UInt32 recordCount{ 0u };
};

/// @brief Pass data of the GPU frustum + Hi-Z instance culling pass.
struct InstanceCullPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 unjitteredViewProj[16]{};
    gp::Float32 prevViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle prevHzb{};
    RDGUAVHandle indirectArgs{};
    RDGUAVHandle indirectCounts{};
    RDGSRVHandle bounds{};
    RDGSRVHandle instanceData{};
    gp::UInt32 instanceCount{ 0u };
    gp::UInt32 indirectViewStride{ 1u };
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
    bool enableFrustum{ true };
    bool enableHZB{ false };
};

/// @brief Pass data of the 5-mip conservative Hi-Z pyramid builder pass.
struct BuildHZBPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle hzbMips[DeferredRenderer::kHzbMipCount]{};
    gp::UInt32 sourceWidth{ 1u };
    gp::UInt32 sourceHeight{ 1u };
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
};

/// @brief Extracts six normalized inward-pointing frustum planes from a column-major `[0, 1]`-depth view-projection
///        matrix (Left, Right, Bottom, Top, Near, Far).
void extractFrustumPlanes(const gp::Float32 (&vp)[16], gp::Float32 (&outPlanes)[6][4]) noexcept
{
    const gp::Float32 r0[4] = { vp[0], vp[4], vp[8], vp[12] };
    const gp::Float32 r1[4] = { vp[1], vp[5], vp[9], vp[13] };
    const gp::Float32 r2[4] = { vp[2], vp[6], vp[10], vp[14] };
    const gp::Float32 r3[4] = { vp[3], vp[7], vp[11], vp[15] };

    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        outPlanes[0][i] = r3[i] + r0[i];   // Left:   x >= -w
        outPlanes[1][i] = r3[i] - r0[i];   // Right:  x <=  w
        outPlanes[2][i] = r3[i] + r1[i];   // Bottom: y >= -w
        outPlanes[3][i] = r3[i] - r1[i];   // Top:    y <=  w
        outPlanes[4][i] = r3[i] - r2[i];   // Near:   z <=  w (Reverse-Z: 1.0 near)
        outPlanes[5][i] = r2[i];           // Far:    z >=  0 (Reverse-Z: 0.0 far)
    }

    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        const gp::Float32 len = std::sqrt(
            outPlanes[p][0] * outPlanes[p][0] + outPlanes[p][1] * outPlanes[p][1] + outPlanes[p][2] * outPlanes[p][2]
        );
        if (len > 1e-6f)
        {
            const gp::Float32 invLen = 1.0f / len;
            outPlanes[p][0] *= invLen;
            outPlanes[p][1] *= invLen;
            outPlanes[p][2] *= invLen;
            outPlanes[p][3] *= invLen;
        }
    }
}

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addCullingPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
    const gp::Float32(&cascadeVP)[kShadowCascadeCount][16] = viewData.cascadeViewProj;
    const gp::UInt32 hzbWidth = getHzbExtent(viewData.width);
    const gp::UInt32 hzbHeight = getHzbExtent(viewData.height);

    // Rotate the Hi-Z pyramid extracted by the previous executed frame; drop it when the render extent changed.
    if (renderer.m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& pool = renderer.m_host->getResourcePool();
        if (renderer.m_pendingHzbHistory.isValid())
        {
            if (renderer.m_hzbHistory.isValid() && renderer.m_hzbHistory != renderer.m_pendingHzbHistory)
            {
                static_cast<void>(pool.releaseExtractedTexture(renderer.m_hzbHistory));
            }
            renderer.m_hzbHistory = renderer.m_pendingHzbHistory;
            renderer.m_pendingHzbHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (renderer.m_hzbHistory.isValid() &&
            (renderer.m_hzbHistoryWidth != hzbWidth || renderer.m_hzbHistoryHeight != hzbHeight))
        {
            static_cast<void>(pool.releaseExtractedTexture(renderer.m_hzbHistory));
            renderer.m_hzbHistory = gp::rdg::RDGPooledTextureHandle{};
        }
    }

    // GPU Scene: mirror the host's scene (via dirty ranges, auto-growing past 4096), then size indirect buffers.
    GpuScene& gpuScene = *renderer.m_gpuScene;
    const bool hasGpuScene = gpuScene.initialize();
    if (hasGpuScene && shadedView != nullptr)
    {
        gpuScene.sync(*shadedView->scene, *shadedView->resources);
    }
    const gp::UInt32 instanceCount = (hasGpuScene && shadedView != nullptr) ? gpuScene.getInstanceCount() : 0u;
    const gp::UInt32 recordCount = hasGpuScene ? gpuScene.getDirtyCount() : 0u;
    const gp::UInt32 materialUploadCount =
        (hasGpuScene && gpuScene.hasDirtyMaterials()) ? gpuScene.getMaterialCount() : 0u;
    const gp::UInt32 gpuSceneCapacity = hasGpuScene ? gpuScene.getCapacity() : GpuScene::kInitialCapacity;
    const gp::UInt32 materialTableCapacity =
        hasGpuScene ? gpuScene.getMaterialCapacity() : GpuScene::kInitialMaterialCapacity;

    constexpr gp::UInt32 kCullViewCount = 1u + kShadowCascadeCount;
    const gp::UInt32 indirectViewStride = (instanceCount > 0u) ? instanceCount : 1u;
    const gp::UInt32 indirectArgCount = kCullViewCount * indirectViewStride;
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    const RDGBufferHandle indirectDrawArgs = builder.createBuffer(
        "IndirectDrawArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "IndirectDrawArgs", indirectArgCount * kIndirectArgStride, kIndirectArgStride, kIndirectRW
        )
    );
    const RDGBufferHandle indirectDrawCounts = builder.createBuffer(
        "IndirectDrawCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "IndirectDrawCounts",
            kCullViewCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kIndirectRW
        )
    );

    RDGTextureHandle hzbHistoryPrev{};
    bool hasValidHzbHistory = false;
    if (renderer.m_host != nullptr && renderer.m_hzbHistory.isValid())
    {
        gp::rhi::resource::Texture* const prevHzb =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_hzbHistory);
        if (prevHzb != nullptr)
        {
            hzbHistoryPrev = builder.importExternalTexture(
                "HZBHistoryPrev", prevHzb, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidHzbHistory = hzbHistoryPrev.isValid();
        }
    }
    if (!hasValidHzbHistory)
    {
        // Frame-0 fallback so `gPrevHZB` always binds a valid SRV image layout; `enableHZB = 0` skips sampling.
        hzbHistoryPrev = builder.createTexture(
            "HZBHistoryFallback",
            makeTargetDesc("HZBHistoryFallback", 1u, 1u, gp::rhi::PixelFormat::R32_Float, kStorage)
        );
    }

    CullingData& culling = builder.getBlackboard().create<CullingData>();
    culling.indirectDrawArgs = indirectDrawArgs;
    culling.indirectDrawCounts = indirectDrawCounts;
    culling.indirectViewStride = indirectViewStride;
    culling.gpuSceneCapacity = gpuSceneCapacity;
    culling.materialTableCapacity = materialTableCapacity;
    if (hasGpuScene)
    {
        const bool isNew = gpuScene.consumeIsNew();
        const bool isMaterialTableNew = gpuScene.consumeIsMaterialTableNew();
        for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
        {
            const GpuSceneBuffer buffer = static_cast<GpuSceneBuffer>(i);
            // Rest state = the state of the buffer's last reader: culling (compute) or the scene vertex stages.
            const ResourceAccess restAccess =
                (buffer == GpuSceneBuffer::Bounds) ? ResourceAccess::SRVCompute : ResourceAccess::SRVGraphicsNonPixel;
            culling.gpuScene[i] = builder.importExternalBuffer(
                GpuScene::getName(buffer),
                gpuScene.getBuffer(buffer),
                isNew ? ResourceAccess::Discard : restAccess,
                restAccess
            );
        }
        culling.materialTable = builder.importExternalBuffer(
            "GpuMaterialTable",
            gpuScene.getMaterialTableBuffer(),
            isMaterialTableNew ? ResourceAccess::Discard : ResourceAccess::SRVGraphicsPixel,
            ResourceAccess::SRVGraphicsPixel
        );
        const RDGBufferHandle upload = builder.importExternalBuffer(
            "GpuSceneUpload",
            gpuScene.getUploadBuffer(),
            isNew ? ResourceAccess::Discard : ResourceAccess::SRVCompute,
            ResourceAccess::SRVCompute
        );

        // Wave 0: dirty instances -> upload buffer, dirty GPU material table -> material buffer, zero indirect counts.
        const RDGBufferHandle materialTable = culling.materialTable;
        static_cast<void>(builder.addPass<SceneUploadPassData>(
            "SceneUpload",
            RDGPassFlags::Copy,
            [&gpuScene, upload, materialTable, indirectDrawCounts, recordCount, materialUploadCount](
                RDGPassBuilder& passBuilder, SceneUploadPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(upload, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(materialTable, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(indirectDrawCounts, ResourceAccess::CopyDest));
            passData.scene = &gpuScene;
            passData.upload = upload;
            passData.materialTable = materialTable;
            passData.indirectCounts = indirectDrawCounts;
            passData.recordCount = recordCount;
            passData.materialCount = materialUploadCount;
        },
            [](const RDGPassExecutionContext& ctx, const SceneUploadPassData& passData) -> void
        {
            if (gp::rhi::resource::Buffer* const countsBuffer = ctx.resources.getBuffer(passData.indirectCounts);
                countsBuffer != nullptr)
            {
                constexpr gp::UInt32 kCountsBytes =
                    (1u + DeferredRenderer::kShadowCascadeCount) * static_cast<gp::UInt32>(sizeof(gp::UInt32));
                void* const mappedCounts = ctx.cmdList.lockBuffer(
                    countsBuffer, 0u, kCountsBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mappedCounts != nullptr)
                {
                    std::memset(mappedCounts, 0, kCountsBytes);
                    ctx.cmdList.unlockBuffer(countsBuffer);
                }
            }

            if (passData.recordCount > 0u)
            {
                gp::rhi::resource::Buffer* const buffer = ctx.resources.getBuffer(passData.upload);
                if (buffer != nullptr)
                {
                    GpuSceneUploadRecord* const records = static_cast<GpuSceneUploadRecord*>(ctx.cmdList.lockBuffer(
                        buffer,
                        0u,
                        passData.recordCount * static_cast<gp::UInt32>(sizeof(GpuSceneUploadRecord)),
                        gp::rhi::resource::ResourceLockMode::WriteOnly
                    ));
                    if (records != nullptr)
                    {
                        passData.scene->writeUploadRecords(records);
                        ctx.cmdList.unlockBuffer(buffer);
                    }
                }
            }

            if (passData.materialCount > 0u)
            {
                gp::rhi::resource::Buffer* const materialBuffer = ctx.resources.getBuffer(passData.materialTable);
                if (materialBuffer != nullptr)
                {
                    GpuMaterial* const materials = static_cast<GpuMaterial*>(ctx.cmdList.lockBuffer(
                        materialBuffer,
                        0u,
                        passData.materialCount * static_cast<gp::UInt32>(sizeof(GpuMaterial)),
                        gp::rhi::resource::ResourceLockMode::WriteOnly
                    ));
                    if (materials != nullptr)
                    {
                        passData.scene->writeMaterialTable(materials);
                        ctx.cmdList.unlockBuffer(materialBuffer);
                    }
                }
            }
        }
        ));

        // Wave 1: upload records -> their slot in every GPU Scene buffer.
        static_cast<void>(builder.addPass<SceneScatterUploadPassData>(
            "SceneScatterUpload",
            RDGPassFlags::Compute,
            [&renderer, &passResources, &settings, &culling, upload, recordCount, gpuSceneCapacity](
                RDGPassBuilder& passBuilder, SceneScatterUploadPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.readBuffer(upload, ResourceAccess::SRVCompute));
            passData.records = passBuilder.createSRV(
                upload,
                makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuSceneUploadRecord)), gpuSceneCapacity)
            );
            for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
            {
                static_cast<void>(passBuilder.writeBuffer(culling.gpuScene[i], ResourceAccess::UAVCompute));
                passData.targets[i] = passBuilder.createUAV(
                    culling.gpuScene[i],
                    makeStructuredBufferUAVDesc(GpuScene::getStride(static_cast<GpuSceneBuffer>(i)), gpuSceneCapacity)
                );
            }
            passData.resources = passResources;
            passData.pipeline = renderer.m_sceneScatterUploadPipeline;
            passData.computeShader = settings.shaders.sceneScatterUploadCS;
            passData.recordCount = recordCount;
        },
            [](const RDGPassExecutionContext& ctx, const SceneScatterUploadPassData& passData) -> void
        {
            if (passData.recordCount == 0u || passData.resources.pipelines == nullptr ||
                passData.resources.shaders == nullptr)
            {
                return;
            }
            gp::rhi::pipeline::ComputePipelineState* const pipeline =
                passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
            gp::rhi::shader::ComputeShader* const shader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
            if (pipeline == nullptr || shader == nullptr)
            {
                return;
            }

            SceneScatterUploadGlobals globals{};
            globals.scatterParams[0] = passData.recordCount;
            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            params.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.records));
            for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
            {
                params.setUAVParameter(2u + i, ctx.resources.getUAV(passData.targets[i]));
            }
            ctx.cmdList.setBatchedShaderParameters(shader, params);
            ctx.cmdList.dispatchComputeShader(getGroupCount(passData.recordCount, 64u), 1u, 1u);
        }
        ));
    }

    // Wave 2: InstanceCull (Async), feeding compacted indirect draw args + counts to shadow, depth, G-buffer, velocity.
    static_cast<void>(builder.addPass<InstanceCullPassData>(
        "InstanceCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         &culling,
         shadedView,
         instanceCount,
         gpuSceneCapacity,
         indirectViewStride,
         indirectArgCount,
         &prevUnjitteredVP,
         &cascadeVP,
         hzbHistoryPrev,
         indirectDrawArgs,
         indirectDrawCounts,
         hzbWidth,
         hzbHeight,
         hasValidHzbHistory,
         &settings](RDGPassBuilder& passBuilder, InstanceCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(indirectDrawArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(indirectDrawCounts, ResourceAccess::UAVCompute));
        const RDGBufferHandle bounds = culling.getGpuScene(GpuSceneBuffer::Bounds);
        const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        if (bounds.isValid() && instanceData.isValid())
        {
            static_cast<void>(passBuilder.readBuffer(bounds, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(instanceData, ResourceAccess::SRVCompute));
            passData.bounds = passBuilder.createSRV(
                bounds, makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::Bounds), gpuSceneCapacity)
            );
            passData.instanceData = passBuilder.createSRV(
                instanceData,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), gpuSceneCapacity)
            );
            passData.instanceCount = instanceCount;
        }
        passData.resources = passResources;
        passData.view = shadedView;
        if (shadedView != nullptr)
        {
            std::memcpy(passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj));
        }
        std::memcpy(passData.prevViewProj, prevUnjitteredVP, sizeof(passData.prevViewProj));
        std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
        passData.pipeline = renderer.m_instanceCullPipeline;
        passData.computeShader = settings.shaders.instanceCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.prevHzb = hzbHistoryPrev;
        passData.indirectArgs =
            passBuilder.createUAV(indirectDrawArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, indirectArgCount));
        passData.indirectCounts = passBuilder.createUAV(
            indirectDrawCounts, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kCullViewCount)
        );
        passData.indirectViewStride = indirectViewStride;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.enableFrustum = settings.enableGPUCulling;
        passData.enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && hasValidHzbHistory &&
                             (shadedView != nullptr) && shadedView->hasPrevViewProjection;
    },
        [](const RDGPassExecutionContext& ctx, const InstanceCullPassData& passData) -> void
    {
        if (passData.view == nullptr || passData.instanceCount == 0u)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        const gp::UInt32 drawCount = passData.instanceCount;
        InstanceCullGlobals globals{};
        std::memcpy(globals.prevViewProj, passData.prevViewProj, sizeof(globals.prevViewProj));
        std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
        extractFrustumPlanes(passData.unjitteredViewProj, globals.frustumPlanes);
        globals.cullParams[0] = static_cast<gp::Float32>(drawCount);
        globals.cullParams[1] = passData.enableFrustum ? 1.0f : 0.0f;
        globals.cullParams[2] = passData.enableHZB ? 1.0f : 0.0f;
        globals.cullParams[3] = static_cast<gp::Float32>(kHzbMipCount - 1u);
        globals.hzbSize[0] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.hzbSize[1] = static_cast<gp::Float32>(passData.hzbHeight);
        globals.hzbSize[2] = static_cast<gp::Float32>(passData.indirectViewStride);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.prevHzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.indirectArgs));
        params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.bounds));
        params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.instanceData));
        params.setUAVParameter(6u, ctx.resources.getUAV(passData.indirectCounts));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(drawCount, 64u), 1u, 1u);
    }
    ));

    // `GeometryPool` vertex streams: written only by uploads outside the graph, so they rest as vertex-stage SRVs and
    // are imported read-only (no barrier).
    if (hasGpuScene && shadedView != nullptr)
    {
        const GeometryPool& pool = shadedView->resources->getGeometryPool();
        gp::rhi::resource::Buffer* const positions = pool.getBuffer(GeometryArena::Position);
        gp::rhi::resource::Buffer* const tangentFrames = pool.getBuffer(GeometryArena::TangentFrame);
        gp::rhi::resource::Buffer* const uv0 = pool.getBuffer(GeometryArena::UV0);
        if (positions != nullptr && tangentFrames != nullptr && uv0 != nullptr)
        {
            culling.positions = builder.importExternalBuffer(
                "GeometryPool.Position",
                positions,
                ResourceAccess::SRVGraphicsNonPixel,
                ResourceAccess::SRVGraphicsNonPixel
            );
            culling.tangentFrames = builder.importExternalBuffer(
                "GeometryPool.TangentFrame",
                tangentFrames,
                ResourceAccess::SRVGraphicsNonPixel,
                ResourceAccess::SRVGraphicsNonPixel
            );
            culling.uv0 = builder.importExternalBuffer(
                "GeometryPool.UV0", uv0, ResourceAccess::SRVGraphicsNonPixel, ResourceAccess::SRVGraphicsNonPixel
            );
        }
    }
}

void DeferredRenderer::addHZBPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 hzbWidth = getHzbExtent(width);
    const gp::UInt32 hzbHeight = getHzbExtent(height);
    const RDGTextureHandle sceneDepth = builder.getBlackboard().get<SceneTextures>().sceneDepth;

    const gp::rhi::resource::TextureDesc hzbDesc =
        TextureCreateDesc::create2D(
            "HZB", static_cast<gp::Int32>(hzbWidth), static_cast<gp::Int32>(hzbHeight), gp::rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(kHzbMipCount))
            .setFlags(kStorage);
    const RDGTextureHandle hzb = builder.createTexture("HZB", hzbDesc);
    renderer.m_hzbHistoryWidth = hzbWidth;
    renderer.m_hzbHistoryHeight = hzbHeight;
    builder.queueTextureExtraction(hzb, &renderer.m_pendingHzbHistory, ResourceAccess::SRVCompute);

    // Wave 2: BuildHZB (Async) overlaps the G-buffer and velocity passes; extracted for next frame's InstanceCull.
    static_cast<void>(builder.addPass<BuildHZBPassData>(
        "BuildHZB",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, sceneDepth, hzb, width, height, hzbWidth, hzbHeight, &settings](
            RDGPassBuilder& passBuilder, BuildHZBPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(hzb, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_buildHzbPipeline;
        passData.computeShader = settings.shaders.buildHzbCS;
        passData.sceneDepth = sceneDepth;
        for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
        {
            passData.hzbMips[mip] = passBuilder.createUAV(hzb, makeTexture2DMipUAVDesc(mip));
        }
        passData.sourceWidth = width;
        passData.sourceHeight = height;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
    },
        [](const RDGPassExecutionContext& ctx, const BuildHZBPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        BuildHZBGlobals globals{};
        globals.sourceSize[0] = static_cast<gp::Float32>(passData.sourceWidth);
        globals.sourceSize[1] = static_cast<gp::Float32>(passData.sourceHeight);
        globals.sourceSize[2] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.sourceSize[3] = static_cast<gp::Float32>(passData.hzbHeight);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
        {
            params.setUAVParameter(2u + mip, ctx.resources.getUAV(passData.hzbMips[mip]));
        }
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.hzbWidth, 16u), getGroupCount(passData.hzbHeight, 16u), 1u
        );
    }
    ));
}

}   // namespace gp::renderer
