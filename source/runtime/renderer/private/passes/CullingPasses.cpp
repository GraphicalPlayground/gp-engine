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

/// @brief `$Globals` of `InstanceCull.hlsl`.
struct InstanceCullGlobals
{
    gp::Float32 hzbViewProj[16];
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
    RDGBufferHandle pass1OccludedCount{};
    RDGBufferHandle hzbSpdCounter{};
    RDGBufferHandle clusterIndirectCounts{};
    RDGBufferHandle pass1OccludedClusterCount{};
    RDGBufferHandle clusterStats{};
    RDGBufferHandle swIndirectArgs{};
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

/// @brief Pass data of the GPU frustum + two-pass Hi-Z instance culling pass (Pass 1 or Pass 2).
struct InstanceCullPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 unjitteredViewProj[16]{};
    gp::Float32 hzbViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle hzb{};
    RDGUAVHandle indirectArgs{};
    RDGUAVHandle indirectCounts{};
    RDGUAVHandle pass1OccludedIndices{};
    RDGUAVHandle pass1OccludedCount{};
    RDGUAVHandle disoccludedIndirectArgs{};
    RDGSRVHandle bounds{};
    RDGSRVHandle instanceData{};
    gp::UInt32 instanceCount{ 0u };
    gp::UInt32 indirectViewStride{ 1u };
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
    gp::UInt32 hzbMipCount{ 1u };
    bool enableFrustum{ true };
    bool enableHZB{ false };
    bool isPass2{ false };
};

/// @brief Pass data of the GPU two-level cluster culling pass (Pass 1 or Pass 2).
struct ClusterCullPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 unjitteredViewProj[16]{};
    gp::Float32 hzbViewProj[16]{};
    gp::Float32 cameraPosition[3]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle hzb{};
    RDGSRVHandle visibleInstanceArgs{};
    RDGSRVHandle instanceCounts{};
    RDGSRVHandle instanceData{};
    RDGSRVHandle worldFromLocal{};
    RDGSRVHandle meshlets{};
    RDGSRVHandle meshletBounds{};
    RDGUAVHandle visibleClusters{};
    RDGUAVHandle clusterIndirectArgs{};
    RDGUAVHandle disoccludedClusterArgs{};
    RDGUAVHandle clusterIndirectCounts{};
    RDGUAVHandle pass1OccludedClusters{};
    RDGUAVHandle pass1OccludedClusterCount{};
    RDGUAVHandle clusterStats{};
    RDGUAVHandle swClusterIndices{};
    RDGUAVHandle swIndirectArgs{};
    gp::UInt32 instanceCount{ 0u };
    gp::UInt32 maxVisibleClusters{ 1u };
    gp::UInt32 viewportWidth{ 1u };
    gp::UInt32 viewportHeight{ 1u };
    gp::UInt32 hzbWidth{ 1u };
    gp::UInt32 hzbHeight{ 1u };
    gp::UInt32 hzbMipCount{ 1u };
    ClusterCullFlags cullFlags{ ClusterCullFlags::None };
    bool isPass2{ false };
};

/// @brief Pass data of the single-pass full-chain conservative Hi-Z pyramid builder pass.
struct BuildHZBPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle hzbMips[DeferredRenderer::kMaxHzbMipCount]{};
    RDGUAVHandle spdCounter{};
    gp::UInt32 sourceWidth{ 1u };
    gp::UInt32 sourceHeight{ 1u };
    gp::UInt32 hzbWidth{ 1u };
    gp::UInt32 hzbHeight{ 1u };
    gp::UInt32 hzbMipCount{ 1u };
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
    const gp::UInt32 hzbMipCount = computeHzbMipCount(hzbWidth, hzbHeight);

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
            kIndirectCountSlotCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kIndirectRW
        )
    );
    const RDGBufferHandle disoccludedIndirectArgs = builder.createBuffer(
        "DisoccludedIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "DisoccludedIndirectArgs", indirectViewStride * kIndirectArgStride, kIndirectArgStride, kIndirectRW
        )
    );
    const RDGBufferHandle pass1OccludedIndices = builder.createBuffer(
        "Pass1OccludedIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "Pass1OccludedIndices",
            indirectViewStride * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );
    const RDGBufferHandle pass1OccludedCount = builder.createBuffer(
        "Pass1OccludedCount",
        gp::rhi::resource::BufferCreateDesc::create(
            "Pass1OccludedCount",
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW
        )
    );
    const RDGBufferHandle hzbSpdCounter = builder.createBuffer(
        "HZBSpdCounter",
        gp::rhi::resource::BufferCreateDesc::create(
            "HZBSpdCounter",
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW
        )
    );

    const gp::UInt32 maxVisibleClusters = (instanceCount > 0u) ? kDefaultMaxVisibleClusters : 1u;
    constexpr gp::UInt32 kClusterIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
    const RDGBufferHandle visibleClusters = builder.createBuffer(
        "VisibleClusters",
        gp::rhi::resource::BufferCreateDesc::create(
            "VisibleClusters",
            maxVisibleClusters * static_cast<gp::UInt32>(sizeof(VisibleCluster)),
            static_cast<gp::UInt32>(sizeof(VisibleCluster)),
            kStructuredRW
        )
    );
    const RDGBufferHandle clusterIndirectArgs = builder.createBuffer(
        "ClusterIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ClusterIndirectArgs", maxVisibleClusters * kClusterIndirectStride, kClusterIndirectStride, kIndirectRW
        )
    );
    const RDGBufferHandle disoccludedClusterArgs = builder.createBuffer(
        "DisoccludedClusterArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "DisoccludedClusterArgs", maxVisibleClusters * kClusterIndirectStride, kClusterIndirectStride, kIndirectRW
        )
    );
    const RDGBufferHandle clusterIndirectCounts = builder.createBuffer(
        "ClusterIndirectCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "ClusterIndirectCounts",
            kClusterCullCountSlotCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kIndirectRW
        )
    );
    const RDGBufferHandle pass1OccludedClusters = builder.createBuffer(
        "Pass1OccludedClusters",
        gp::rhi::resource::BufferCreateDesc::create(
            "Pass1OccludedClusters",
            maxVisibleClusters * static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)),
            static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)),
            kStructuredRW
        )
    );
    const RDGBufferHandle pass1OccludedClusterCount = builder.createBuffer(
        "Pass1OccludedClusterCount",
        gp::rhi::resource::BufferCreateDesc::create(
            "Pass1OccludedClusterCount",
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW
        )
    );
    const RDGBufferHandle clusterStats = builder.createBuffer(
        "ClusterStats",
        gp::rhi::resource::BufferCreateDesc::create(
            "ClusterStats",
            kClusterCullStatsCounterCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW
        )
    );
    const RDGBufferHandle swClusterIndices = builder.createBuffer(
        "SwClusterIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "SwClusterIndices",
            maxVisibleClusters * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );
    const RDGBufferHandle swIndirectArgs = builder.createBuffer(
        "SwRasterIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "SwRasterIndirectArgs",
            kSwClusterIndirectArgsUintCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW |
                gp::rhi::resource::BufferUsageFlags::DrawIndirect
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
    culling.disoccludedIndirectArgs = disoccludedIndirectArgs;
    culling.pass1OccludedIndices = pass1OccludedIndices;
    culling.pass1OccludedCount = pass1OccludedCount;
    culling.instanceCount = instanceCount;
    culling.hzbSpdCounter = hzbSpdCounter;
    culling.visibleClusters = visibleClusters;
    culling.clusterIndirectArgs = clusterIndirectArgs;
    culling.disoccludedClusterArgs = disoccludedClusterArgs;
    culling.clusterIndirectCounts = clusterIndirectCounts;
    culling.pass1OccludedClusters = pass1OccludedClusters;
    culling.pass1OccludedClusterCount = pass1OccludedClusterCount;
    culling.clusterStats = clusterStats;
    culling.swClusterIndices = swClusterIndices;
    culling.swIndirectArgs = swIndirectArgs;
    culling.maxVisibleClusters = maxVisibleClusters;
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
            [&gpuScene,
             upload,
             materialTable,
             indirectDrawCounts,
             pass1OccludedCount,
             hzbSpdCounter,
             clusterIndirectCounts,
             pass1OccludedClusterCount,
             clusterStats,
             swIndirectArgs,
             recordCount,
             materialUploadCount](RDGPassBuilder& passBuilder, SceneUploadPassData& passData) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(upload, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(materialTable, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(indirectDrawCounts, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(pass1OccludedCount, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(hzbSpdCounter, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(clusterIndirectCounts, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(pass1OccludedClusterCount, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(clusterStats, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(swIndirectArgs, ResourceAccess::CopyDest));
            passData.scene = &gpuScene;
            passData.upload = upload;
            passData.materialTable = materialTable;
            passData.indirectCounts = indirectDrawCounts;
            passData.pass1OccludedCount = pass1OccludedCount;
            passData.hzbSpdCounter = hzbSpdCounter;
            passData.clusterIndirectCounts = clusterIndirectCounts;
            passData.pass1OccludedClusterCount = pass1OccludedClusterCount;
            passData.clusterStats = clusterStats;
            passData.swIndirectArgs = swIndirectArgs;
            passData.recordCount = recordCount;
            passData.materialCount = materialUploadCount;
        },
            [](const RDGPassExecutionContext& ctx, const SceneUploadPassData& passData) -> void
        {
            if (gp::rhi::resource::Buffer* const countsBuffer = ctx.resources.getBuffer(passData.indirectCounts);
                countsBuffer != nullptr)
            {
                constexpr gp::UInt32 kCountsBytes =
                    kIndirectCountSlotCount * static_cast<gp::UInt32>(sizeof(gp::UInt32));
                void* const mappedCounts = ctx.cmdList.lockBuffer(
                    countsBuffer, 0u, kCountsBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mappedCounts != nullptr)
                {
                    std::memset(mappedCounts, 0, kCountsBytes);
                    ctx.cmdList.unlockBuffer(countsBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const occludedCountBuffer =
                    ctx.resources.getBuffer(passData.pass1OccludedCount);
                occludedCountBuffer != nullptr)
            {
                constexpr gp::UInt32 kCountBytes = static_cast<gp::UInt32>(sizeof(gp::UInt32));
                void* const mappedOccludedCount = ctx.cmdList.lockBuffer(
                    occludedCountBuffer, 0u, kCountBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mappedOccludedCount != nullptr)
                {
                    std::memset(mappedOccludedCount, 0, kCountBytes);
                    ctx.cmdList.unlockBuffer(occludedCountBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const spdCounterBuffer = ctx.resources.getBuffer(passData.hzbSpdCounter);
                spdCounterBuffer != nullptr)
            {
                constexpr gp::UInt32 kCounterBytes = static_cast<gp::UInt32>(sizeof(gp::UInt32));
                void* const mappedCounter = ctx.cmdList.lockBuffer(
                    spdCounterBuffer, 0u, kCounterBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mappedCounter != nullptr)
                {
                    std::memset(mappedCounter, 0, kCounterBytes);
                    ctx.cmdList.unlockBuffer(spdCounterBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const clusterCountsBuffer =
                    ctx.resources.getBuffer(passData.clusterIndirectCounts);
                clusterCountsBuffer != nullptr)
            {
                // Two VkDrawMeshTasksIndirectCommandEXT triples: `{ 0, 1, 1, 0, 1, 1 }`.
                const gp::UInt32 initialCounts[kClusterCullCountSlotCount] = { 0u, 1u, 1u, 0u, 1u, 1u };
                constexpr gp::UInt32 kClusterCountsBytes = sizeof(initialCounts);
                void* const mapped = ctx.cmdList.lockBuffer(
                    clusterCountsBuffer, 0u, kClusterCountsBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mapped != nullptr)
                {
                    std::memcpy(mapped, initialCounts, kClusterCountsBytes);
                    ctx.cmdList.unlockBuffer(clusterCountsBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const occludedClusterCountBuffer =
                    ctx.resources.getBuffer(passData.pass1OccludedClusterCount);
                occludedClusterCountBuffer != nullptr)
            {
                constexpr gp::UInt32 kCountBytes = static_cast<gp::UInt32>(sizeof(gp::UInt32));
                void* const mapped = ctx.cmdList.lockBuffer(
                    occludedClusterCountBuffer, 0u, kCountBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mapped != nullptr)
                {
                    std::memset(mapped, 0, kCountBytes);
                    ctx.cmdList.unlockBuffer(occludedClusterCountBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const statsBuffer = ctx.resources.getBuffer(passData.clusterStats);
                statsBuffer != nullptr)
            {
                constexpr gp::UInt32 kStatsBytes =
                    kClusterCullStatsCounterCount * static_cast<gp::UInt32>(sizeof(gp::UInt32));
                void* const mapped = ctx.cmdList.lockBuffer(
                    statsBuffer, 0u, kStatsBytes, gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mapped != nullptr)
                {
                    std::memset(mapped, 0, kStatsBytes);
                    ctx.cmdList.unlockBuffer(statsBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const swArgsBuffer = ctx.resources.getBuffer(passData.swIndirectArgs);
                swArgsBuffer != nullptr)
            {
                const gp::UInt32 initialSwArgs[kSwClusterIndirectArgsUintCount] = { 0u, 1u, 1u };
                void* const mapped = ctx.cmdList.lockBuffer(
                    swArgsBuffer, 0u, sizeof(initialSwArgs), gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mapped != nullptr)
                {
                    std::memcpy(mapped, initialSwArgs, sizeof(initialSwArgs));
                    ctx.cmdList.unlockBuffer(swArgsBuffer);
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

    // Wave 2: InstanceCull (Pass 1, Async), feeding compacted indirect draw args + counts to shadow cascades and
    // Pass 1 depth pre-pass, and recording Pass-1-occluded draw indices for InstanceCullPass2.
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
         disoccludedIndirectArgs,
         pass1OccludedIndices,
         pass1OccludedCount,
         hzbWidth,
         hzbHeight,
         hzbMipCount,
         hasValidHzbHistory,
         &settings](RDGPassBuilder& passBuilder, InstanceCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(indirectDrawArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(indirectDrawCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(pass1OccludedIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(pass1OccludedCount, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(disoccludedIndirectArgs, ResourceAccess::UAVCompute));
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
        std::memcpy(passData.hzbViewProj, prevUnjitteredVP, sizeof(passData.hzbViewProj));
        std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
        passData.pipeline = renderer.m_instanceCullPipeline;
        passData.computeShader = settings.shaders.instanceCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.hzb = hzbHistoryPrev;
        passData.indirectArgs =
            passBuilder.createUAV(indirectDrawArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, indirectArgCount));
        passData.indirectCounts = passBuilder.createUAV(
            indirectDrawCounts,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kIndirectCountSlotCount)
        );
        passData.pass1OccludedIndices = passBuilder.createUAV(
            pass1OccludedIndices,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), indirectViewStride)
        );
        passData.pass1OccludedCount = passBuilder.createUAV(
            pass1OccludedCount, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u)
        );
        passData.disoccludedIndirectArgs = passBuilder.createUAV(
            disoccludedIndirectArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, indirectViewStride)
        );
        passData.indirectViewStride = indirectViewStride;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.hzbMipCount = hzbMipCount;
        passData.enableFrustum = settings.enableGPUCulling;
        passData.enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && hasValidHzbHistory &&
                             (shadedView != nullptr) && shadedView->hasPrevViewProjection;
        passData.isPass2 = false;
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
        std::memcpy(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
        std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
        extractFrustumPlanes(passData.unjitteredViewProj, globals.frustumPlanes);
        globals.cullParams[0] = static_cast<gp::Float32>(drawCount);
        globals.cullParams[1] = passData.enableFrustum ? 1.0f : 0.0f;
        globals.cullParams[2] = passData.enableHZB ? 1.0f : 0.0f;
        globals.cullParams[3] =
            static_cast<gp::Float32>((passData.hzbMipCount > 0u) ? (passData.hzbMipCount - 1u) : 0u);
        globals.hzbSize[0] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.hzbSize[1] = static_cast<gp::Float32>(passData.hzbHeight);
        globals.hzbSize[2] = static_cast<gp::Float32>(passData.indirectViewStride);
        globals.hzbSize[3] = passData.isPass2 ? 1.0f : 0.0f;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.indirectArgs));
        params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.bounds));
        params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.instanceData));
        params.setUAVParameter(6u, ctx.resources.getUAV(passData.indirectCounts));
        params.setUAVParameter(7u, ctx.resources.getUAV(passData.pass1OccludedIndices));
        params.setUAVParameter(8u, ctx.resources.getUAV(passData.pass1OccludedCount));
        params.setUAVParameter(9u, ctx.resources.getUAV(passData.disoccludedIndirectArgs));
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

        gp::rhi::resource::Buffer* const meshlets = pool.getBuffer(GeometryArena::Meshlet);
        gp::rhi::resource::Buffer* const meshletBounds = pool.getBuffer(GeometryArena::MeshletBounds);
        gp::rhi::resource::Buffer* const meshletVertices = pool.getBuffer(GeometryArena::MeshletVertex);
        gp::rhi::resource::Buffer* const meshletTriangles = pool.getBuffer(GeometryArena::MeshletTriangle);
        if (meshlets != nullptr && meshletBounds != nullptr)
        {
            culling.meshlets = builder.importExternalBuffer(
                "GeometryPool.Meshlet", meshlets, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            culling.meshletBounds = builder.importExternalBuffer(
                "GeometryPool.MeshletBounds", meshletBounds, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            culling.meshletCapacity =
                static_cast<gp::UInt32>(meshlets->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet));
        }
        if (meshletVertices != nullptr && meshletTriangles != nullptr)
        {
            culling.meshletVertices = builder.importExternalBuffer(
                "GeometryPool.MeshletVertex",
                meshletVertices,
                ResourceAccess::SRVGraphicsNonPixel,
                ResourceAccess::SRVGraphicsNonPixel
            );
            culling.meshletTriangles = builder.importExternalBuffer(
                "GeometryPool.MeshletTriangle",
                meshletTriangles,
                ResourceAccess::SRVGraphicsNonPixel,
                ResourceAccess::SRVGraphicsNonPixel
            );
        }
        culling.allInstancesHaveMeshlets = gpuScene.hasAllMeshlets();
    }

    // Wave 2b: ClusterCull (Pass 1, Async), expanding visible instances from `InstanceCull` into compacted visible
    // clusters via frustum, normal-cone backface, subpixel, and previous-frame Hi-Z tests.
    static_cast<void>(builder.addPass<ClusterCullPassData>(
        "ClusterCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         &culling,
         shadedView,
         instanceCount,
         gpuSceneCapacity,
         indirectArgCount,
         maxVisibleClusters,
         &prevUnjitteredVP,
         hzbHistoryPrev,
         viewWidth = viewData.width,
         viewHeight = viewData.height,
         useSwRaster = viewData.useSwRaster,
         hzbWidth,
         hzbHeight,
         hzbMipCount,
         hasValidHzbHistory,
         &settings](RDGPassBuilder& passBuilder, ClusterCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.indirectDrawArgs, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.indirectDrawCounts, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.visibleClusters, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedClusterArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedClusters, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedClusterCount, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swClusterIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));

        const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
        if (instanceData.isValid() && worldFromLocal.isValid() && culling.meshlets.isValid() &&
            culling.meshletBounds.isValid())
        {
            static_cast<void>(passBuilder.readBuffer(instanceData, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(worldFromLocal, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.meshletBounds, ResourceAccess::SRVCompute));
            passData.instanceData = passBuilder.createSRV(
                instanceData,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), gpuSceneCapacity)
            );
            passData.worldFromLocal = passBuilder.createSRV(
                worldFromLocal,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), gpuSceneCapacity)
            );
            const GeometryPool& pool = shadedView->resources->getGeometryPool();
            const gp::UInt32 meshletCapacity = static_cast<gp::UInt32>(
                pool.getBuffer(GeometryArena::Meshlet)->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet)
            );
            passData.meshlets = passBuilder.createSRV(
                culling.meshlets,
                makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), meshletCapacity)
            );
            passData.meshletBounds = passBuilder.createSRV(
                culling.meshletBounds,
                makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::MeshletBounds), meshletCapacity)
            );
            passData.instanceCount = instanceCount;
        }

        passData.resources = passResources;
        passData.view = shadedView;
        if (shadedView != nullptr)
        {
            std::memcpy(passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj));
            std::memcpy(passData.cameraPosition, shadedView->cameraPosition, sizeof(passData.cameraPosition));
        }
        std::memcpy(passData.hzbViewProj, prevUnjitteredVP, sizeof(passData.hzbViewProj));
        passData.pipeline = renderer.m_clusterCullPipeline;
        passData.computeShader = settings.shaders.clusterCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.hzb = hzbHistoryPrev;
        passData.visibleInstanceArgs = passBuilder.createSRV(
            culling.indirectDrawArgs, makeStructuredBufferSRVDesc(kIndirectArgStride, indirectArgCount)
        );
        passData.instanceCounts = passBuilder.createSRV(
            culling.indirectDrawCounts,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kIndirectCountSlotCount)
        );
        passData.visibleClusters = passBuilder.createUAV(
            culling.visibleClusters,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), maxVisibleClusters)
        );
        passData.clusterIndirectArgs = passBuilder.createUAV(
            culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, maxVisibleClusters)
        );
        passData.disoccludedClusterArgs = passBuilder.createUAV(
            culling.disoccludedClusterArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, maxVisibleClusters)
        );
        passData.clusterIndirectCounts = passBuilder.createUAV(
            culling.clusterIndirectCounts,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kClusterCullCountSlotCount)
        );
        passData.pass1OccludedClusters = passBuilder.createUAV(
            culling.pass1OccludedClusters,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)), maxVisibleClusters)
        );
        passData.pass1OccludedClusterCount = passBuilder.createUAV(
            culling.pass1OccludedClusterCount,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u)
        );
        passData.clusterStats = passBuilder.createUAV(
            culling.clusterStats,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kClusterCullStatsCounterCount)
        );
        passData.swClusterIndices = passBuilder.createUAV(
            culling.swClusterIndices,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), maxVisibleClusters)
        );
        passData.swIndirectArgs = passBuilder.createUAV(
            culling.swIndirectArgs,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kSwClusterIndirectArgsUintCount)
        );
        passData.maxVisibleClusters = maxVisibleClusters;
        passData.viewportWidth = viewWidth;
        passData.viewportHeight = viewHeight;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.hzbMipCount = hzbMipCount;
        ClusterCullFlags flags = ClusterCullFlags::None;
        if (settings.enableGPUCulling)
        {
            flags |= ClusterCullFlags::Frustum | ClusterCullFlags::NormalCone | ClusterCullFlags::Subpixel;
            if (settings.enableHZBOcclusion && hasValidHzbHistory && (shadedView != nullptr) &&
                shadedView->hasPrevViewProjection)
            {
                flags |= ClusterCullFlags::HZB;
            }
        }
        if (useSwRaster)
        {
            flags |= ClusterCullFlags::SplitSwRaster;
        }
        passData.cullFlags = flags;
        passData.isPass2 = false;
    },
        [](const RDGPassExecutionContext& ctx, const ClusterCullPassData& passData) -> void
    {
        if (passData.view == nullptr || passData.instanceCount == 0u || !passData.meshlets.isValid() ||
            !passData.pipeline.isValid() || passData.resources.pipelines == nullptr ||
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

        ClusterCullParams globals{};
        std::memcpy(globals.viewProj, passData.unjitteredViewProj, sizeof(globals.viewProj));
        std::memcpy(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
        extractFrustumPlanes(passData.unjitteredViewProj, globals.frustumPlanes);
        globals.cameraPosition[0] = passData.cameraPosition[0];
        globals.cameraPosition[1] = passData.cameraPosition[1];
        globals.cameraPosition[2] = passData.cameraPosition[2];
        globals.viewportSize[0] = static_cast<gp::Float32>(passData.viewportWidth);
        globals.viewportSize[1] = static_cast<gp::Float32>(passData.viewportHeight);
        globals.viewportSize[2] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.viewportSize[3] = static_cast<gp::Float32>(passData.hzbHeight);
        globals.cullFlags[0] = static_cast<gp::UInt32>(passData.cullFlags);
        globals.cullFlags[1] = (passData.hzbMipCount > 0u) ? (passData.hzbMipCount - 1u) : 0u;
        globals.cullFlags[2] = passData.maxVisibleClusters;
        globals.cullFlags[3] = 0u;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.visibleInstanceArgs));
        params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.instanceCounts));
        params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.instanceData));
        params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.worldFromLocal));
        params.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.meshlets));
        params.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.meshletBounds));
        params.setUAVParameter(9u, ctx.resources.getUAV(passData.visibleClusters));
        params.setUAVParameter(10u, ctx.resources.getUAV(passData.clusterIndirectArgs));
        params.setUAVParameter(11u, ctx.resources.getUAV(passData.disoccludedClusterArgs));
        params.setUAVParameter(12u, ctx.resources.getUAV(passData.clusterIndirectCounts));
        params.setUAVParameter(13u, ctx.resources.getUAV(passData.pass1OccludedClusters));
        params.setUAVParameter(14u, ctx.resources.getUAV(passData.pass1OccludedClusterCount));
        params.setUAVParameter(15u, ctx.resources.getUAV(passData.clusterStats));
        params.setUAVParameter(16u, ctx.resources.getUAV(passData.swClusterIndices));
        params.setUAVParameter(17u, ctx.resources.getUAV(passData.swIndirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(passData.instanceCount, 1u, 1u);
    }
    ));
}

gp::rdg::RDGTextureHandle DeferredRenderer::addBuildHzbPass(
    gp::rdg::RDGBuilder& builder,
    DeferredRenderer& renderer,
    const RDGTextureHandle sceneDepth,
    const char* const passName,
    const char* const textureName,
    gp::rdg::RDGPooledTextureHandle* const outExtractTarget
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 hzbWidth = getHzbExtent(width);
    const gp::UInt32 hzbHeight = getHzbExtent(height);
    const gp::UInt32 hzbMipCount = computeHzbMipCount(hzbWidth, hzbHeight);
    const RDGBufferHandle spdCounter = builder.getBlackboard().get<CullingData>().hzbSpdCounter;

    const gp::rhi::resource::TextureDesc hzbDesc = TextureCreateDesc::create2D(
                                                       textureName,
                                                       static_cast<gp::Int32>(hzbWidth),
                                                       static_cast<gp::Int32>(hzbHeight),
                                                       gp::rhi::PixelFormat::R32_Float
    )
                                                       .setNumMips(static_cast<gp::UInt8>(hzbMipCount))
                                                       .setFlags(kStorage);
    const RDGTextureHandle hzb = builder.createTexture(textureName, hzbDesc);
    RDGTextureHandle hzbDummyMips{};
    if (hzbMipCount < kMaxHzbMipCount)
    {
        const gp::rhi::resource::TextureDesc dummyDesc =
            TextureCreateDesc::create2DArray(
                "HZBDummyMips", 1, 1, static_cast<gp::UInt16>(kMaxHzbMipCount), gp::rhi::PixelFormat::R32_Float
            )
                .setFlags(kStorage);
        hzbDummyMips = builder.createTexture("HZBDummyMips", dummyDesc);
    }
    if (outExtractTarget != nullptr)
    {
        renderer.m_hzbHistoryWidth = hzbWidth;
        renderer.m_hzbHistoryHeight = hzbHeight;
        builder.queueTextureExtraction(hzb, outExtractTarget, ResourceAccess::SRVCompute);
    }

    static_cast<void>(builder.addPass<BuildHZBPassData>(
        passName,
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         sceneDepth,
         hzb,
         hzbDummyMips,
         spdCounter,
         width,
         height,
         hzbWidth,
         hzbHeight,
         hzbMipCount,
         &settings](RDGPassBuilder& passBuilder, BuildHZBPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(hzb, ResourceAccess::UAVCompute));
        if (hzbDummyMips.isValid())
        {
            static_cast<void>(passBuilder.writeTexture(hzbDummyMips, ResourceAccess::UAVCompute));
        }
        static_cast<void>(passBuilder.writeBuffer(spdCounter, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_buildHzbPipeline;
        passData.computeShader = settings.shaders.buildHzbCS;
        passData.sceneDepth = sceneDepth;
        for (gp::UInt32 mip = 0u; mip < hzbMipCount; ++mip)
        {
            passData.hzbMips[mip] = passBuilder.createUAV(hzb, makeTexture2DMipUAVDesc(mip));
        }
        // Bind distinct 1x1 dummy slices to unused trailing shader mip slots so every UAV slot has a unique
        // subresource (no UAV aliasing in ValidationRHI, valid VkImageView in every Vulkan descriptor slot).
        for (gp::UInt32 mip = hzbMipCount; mip < kMaxHzbMipCount; ++mip)
        {
            const gp::rhi::view::ViewDesc dummySliceDesc =
                gp::rhi::view::ViewDesc::createTextureUAV()
                    .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
                    .setMipLevel(0u)
                    .setArrayRange(static_cast<gp::UInt16>(mip), 1u)
                    .asViewDesc();
            passData.hzbMips[mip] = passBuilder.createUAV(hzbDummyMips, dummySliceDesc);
        }
        passData.spdCounter = passBuilder.createUAV(
            spdCounter, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u)
        );
        passData.sourceWidth = width;
        passData.sourceHeight = height;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.hzbMipCount = hzbMipCount;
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

        const BuildHzbParams globals =
            makeBuildHzbParams(passData.sourceWidth, passData.sourceHeight, passData.hzbWidth, passData.hzbHeight);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        for (gp::UInt32 mip = 0u; mip < kMaxHzbMipCount; ++mip)
        {
            params.setUAVParameter(2u + mip, ctx.resources.getUAV(passData.hzbMips[mip]));
        }
        params.setUAVParameter(2u + kMaxHzbMipCount, ctx.resources.getUAV(passData.spdCounter));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(globals.spdParams[2], globals.spdParams[3], 1u);
    }
    ));
    return hzb;
}

void DeferredRenderer::addInstanceCullPass2(
    gp::rdg::RDGBuilder& builder, DeferredRenderer& renderer, const RDGTextureHandle hzbPass1
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const gp::UInt32 hzbWidth = getHzbExtent(viewData.width);
    const gp::UInt32 hzbHeight = getHzbExtent(viewData.height);
    const gp::UInt32 hzbMipCount = computeHzbMipCount(hzbWidth, hzbHeight);
    constexpr gp::UInt32 kCullViewCount = 1u + kShadowCascadeCount;
    const gp::UInt32 indirectViewStride = culling.indirectViewStride;
    const gp::UInt32 indirectArgCount = kCullViewCount * indirectViewStride;
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));

    static_cast<void>(builder.addPass<InstanceCullPassData>(
        "InstanceCullPass2",
        RDGPassFlags::Compute,
        [&renderer,
         &passResources,
         &culling,
         shadedView,
         indirectViewStride,
         indirectArgCount,
         hzbPass1,
         hzbWidth,
         hzbHeight,
         hzbMipCount,
         &settings](RDGPassBuilder& passBuilder, InstanceCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbPass1, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.indirectDrawArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.indirectDrawCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedCount, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedIndirectArgs, ResourceAccess::UAVCompute));
        const RDGBufferHandle bounds = culling.getGpuScene(GpuSceneBuffer::Bounds);
        const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        if (bounds.isValid() && instanceData.isValid())
        {
            static_cast<void>(passBuilder.readBuffer(bounds, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(instanceData, ResourceAccess::SRVCompute));
            passData.bounds = passBuilder.createSRV(
                bounds,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::Bounds), culling.gpuSceneCapacity)
            );
            passData.instanceData = passBuilder.createSRV(
                instanceData,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
            );
            passData.instanceCount = culling.instanceCount;
        }
        passData.resources = passResources;
        passData.view = shadedView;
        if (shadedView != nullptr)
        {
            std::memcpy(passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj));
            std::memcpy(passData.hzbViewProj, shadedView->viewProjection, sizeof(passData.hzbViewProj));
        }
        passData.pipeline = renderer.m_instanceCullPipeline;
        passData.computeShader = settings.shaders.instanceCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.hzb = hzbPass1;
        passData.indirectArgs = passBuilder.createUAV(
            culling.indirectDrawArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, indirectArgCount)
        );
        passData.indirectCounts = passBuilder.createUAV(
            culling.indirectDrawCounts,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kIndirectCountSlotCount)
        );
        passData.pass1OccludedIndices = passBuilder.createUAV(
            culling.pass1OccludedIndices,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), indirectViewStride)
        );
        passData.pass1OccludedCount = passBuilder.createUAV(
            culling.pass1OccludedCount, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u)
        );
        passData.disoccludedIndirectArgs = passBuilder.createUAV(
            culling.disoccludedIndirectArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, indirectViewStride)
        );
        passData.indirectViewStride = indirectViewStride;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.hzbMipCount = hzbMipCount;
        passData.enableFrustum = settings.enableGPUCulling;
        passData.enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && (shadedView != nullptr);
        passData.isPass2 = true;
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
        std::memcpy(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
        globals.cullParams[0] = static_cast<gp::Float32>(drawCount);
        globals.cullParams[1] = passData.enableFrustum ? 1.0f : 0.0f;
        globals.cullParams[2] = passData.enableHZB ? 1.0f : 0.0f;
        globals.cullParams[3] =
            static_cast<gp::Float32>((passData.hzbMipCount > 0u) ? (passData.hzbMipCount - 1u) : 0u);
        globals.hzbSize[0] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.hzbSize[1] = static_cast<gp::Float32>(passData.hzbHeight);
        globals.hzbSize[2] = static_cast<gp::Float32>(passData.indirectViewStride);
        globals.hzbSize[3] = 1.0f;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.indirectArgs));
        params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.bounds));
        params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.instanceData));
        params.setUAVParameter(6u, ctx.resources.getUAV(passData.indirectCounts));
        params.setUAVParameter(7u, ctx.resources.getUAV(passData.pass1OccludedIndices));
        params.setUAVParameter(8u, ctx.resources.getUAV(passData.pass1OccludedCount));
        params.setUAVParameter(9u, ctx.resources.getUAV(passData.disoccludedIndirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(drawCount, 64u), 1u, 1u);
    }
    ));
}

void DeferredRenderer::addClusterCullPass2(
    gp::rdg::RDGBuilder& builder, DeferredRenderer& renderer, const RDGTextureHandle hzbPass1
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const gp::UInt32 hzbWidth = getHzbExtent(viewData.width);
    const gp::UInt32 hzbHeight = getHzbExtent(viewData.height);
    const gp::UInt32 hzbMipCount = computeHzbMipCount(hzbWidth, hzbHeight);
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    constexpr gp::UInt32 kClusterIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));

    static_cast<void>(builder.addPass<ClusterCullPassData>(
        "ClusterCullPass2",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [&renderer,
         &passResources,
         &culling,
         shadedView,
         hzbPass1,
         viewWidth = viewData.width,
         viewHeight = viewData.height,
         useSwRaster = viewData.useSwRaster,
         hzbWidth,
         hzbHeight,
         hzbMipCount,
         &settings](RDGPassBuilder& passBuilder, ClusterCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbPass1, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.disoccludedIndirectArgs, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.indirectDrawCounts, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.visibleClusters, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedClusterArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedClusters, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedClusterCount, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swClusterIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));

        const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
        if (instanceData.isValid() && worldFromLocal.isValid() && culling.meshlets.isValid() &&
            culling.meshletBounds.isValid())
        {
            static_cast<void>(passBuilder.readBuffer(instanceData, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(worldFromLocal, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.meshletBounds, ResourceAccess::SRVCompute));
            passData.instanceData = passBuilder.createSRV(
                instanceData,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
            );
            passData.worldFromLocal = passBuilder.createSRV(
                worldFromLocal,
                makeStructuredBufferSRVDesc(
                    GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity
                )
            );
            const GeometryPool& pool = shadedView->resources->getGeometryPool();
            const gp::UInt32 meshletCapacity = static_cast<gp::UInt32>(
                pool.getBuffer(GeometryArena::Meshlet)->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet)
            );
            passData.meshlets = passBuilder.createSRV(
                culling.meshlets,
                makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), meshletCapacity)
            );
            passData.meshletBounds = passBuilder.createSRV(
                culling.meshletBounds,
                makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::MeshletBounds), meshletCapacity)
            );
            passData.instanceCount = culling.instanceCount;
        }

        passData.resources = passResources;
        passData.view = shadedView;
        if (shadedView != nullptr)
        {
            std::memcpy(passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj));
            std::memcpy(passData.hzbViewProj, shadedView->viewProjection, sizeof(passData.hzbViewProj));
            std::memcpy(passData.cameraPosition, shadedView->cameraPosition, sizeof(passData.cameraPosition));
        }
        passData.pipeline = renderer.m_clusterCullPipeline;
        passData.computeShader = settings.shaders.clusterCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.hzb = hzbPass1;
        passData.visibleInstanceArgs = passBuilder.createSRV(
            culling.disoccludedIndirectArgs, makeStructuredBufferSRVDesc(kIndirectArgStride, culling.indirectViewStride)
        );
        passData.instanceCounts = passBuilder.createSRV(
            culling.indirectDrawCounts,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kIndirectCountSlotCount)
        );
        passData.visibleClusters = passBuilder.createUAV(
            culling.visibleClusters,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
        );
        passData.clusterIndirectArgs = passBuilder.createUAV(
            culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
        );
        passData.disoccludedClusterArgs = passBuilder.createUAV(
            culling.disoccludedClusterArgs,
            makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
        );
        passData.clusterIndirectCounts = passBuilder.createUAV(
            culling.clusterIndirectCounts,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kClusterCullCountSlotCount)
        );
        passData.pass1OccludedClusters = passBuilder.createUAV(
            culling.pass1OccludedClusters,
            makeStructuredBufferUAVDesc(
                static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)), culling.maxVisibleClusters
            )
        );
        passData.pass1OccludedClusterCount = passBuilder.createUAV(
            culling.pass1OccludedClusterCount,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u)
        );
        passData.clusterStats = passBuilder.createUAV(
            culling.clusterStats,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kClusterCullStatsCounterCount)
        );
        passData.swClusterIndices = passBuilder.createUAV(
            culling.swClusterIndices,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), culling.maxVisibleClusters)
        );
        passData.swIndirectArgs = passBuilder.createUAV(
            culling.swIndirectArgs,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kSwClusterIndirectArgsUintCount)
        );
        passData.maxVisibleClusters = culling.maxVisibleClusters;
        passData.viewportWidth = viewWidth;
        passData.viewportHeight = viewHeight;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.hzbMipCount = hzbMipCount;
        ClusterCullFlags flags = ClusterCullFlags::None;
        if (settings.enableGPUCulling)
        {
            flags |= ClusterCullFlags::Frustum | ClusterCullFlags::NormalCone | ClusterCullFlags::Subpixel;
            if (settings.enableHZBOcclusion && (shadedView != nullptr))
            {
                flags |= ClusterCullFlags::HZB;
            }
        }
        if (useSwRaster)
        {
            flags |= ClusterCullFlags::SplitSwRaster;
        }
        passData.cullFlags = flags;
        passData.isPass2 = true;
    },
        [](const RDGPassExecutionContext& ctx, const ClusterCullPassData& passData) -> void
    {
        if (passData.view == nullptr || passData.instanceCount == 0u || !passData.meshlets.isValid() ||
            !passData.pipeline.isValid() || passData.resources.pipelines == nullptr ||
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

        ClusterCullParams globals{};
        std::memcpy(globals.viewProj, passData.unjitteredViewProj, sizeof(globals.viewProj));
        std::memcpy(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
        extractFrustumPlanes(passData.unjitteredViewProj, globals.frustumPlanes);
        globals.cameraPosition[0] = passData.cameraPosition[0];
        globals.cameraPosition[1] = passData.cameraPosition[1];
        globals.cameraPosition[2] = passData.cameraPosition[2];
        globals.viewportSize[0] = static_cast<gp::Float32>(passData.viewportWidth);
        globals.viewportSize[1] = static_cast<gp::Float32>(passData.viewportHeight);
        globals.viewportSize[2] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.viewportSize[3] = static_cast<gp::Float32>(passData.hzbHeight);
        globals.cullFlags[0] = static_cast<gp::UInt32>(passData.cullFlags);
        globals.cullFlags[1] = (passData.hzbMipCount > 0u) ? (passData.hzbMipCount - 1u) : 0u;
        globals.cullFlags[2] = passData.maxVisibleClusters;
        globals.cullFlags[3] = 1u;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.visibleInstanceArgs));
        params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.instanceCounts));
        params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.instanceData));
        params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.worldFromLocal));
        params.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.meshlets));
        params.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.meshletBounds));
        params.setUAVParameter(9u, ctx.resources.getUAV(passData.visibleClusters));
        params.setUAVParameter(10u, ctx.resources.getUAV(passData.clusterIndirectArgs));
        params.setUAVParameter(11u, ctx.resources.getUAV(passData.disoccludedClusterArgs));
        params.setUAVParameter(12u, ctx.resources.getUAV(passData.clusterIndirectCounts));
        params.setUAVParameter(13u, ctx.resources.getUAV(passData.pass1OccludedClusters));
        params.setUAVParameter(14u, ctx.resources.getUAV(passData.pass1OccludedClusterCount));
        params.setUAVParameter(15u, ctx.resources.getUAV(passData.clusterStats));
        params.setUAVParameter(16u, ctx.resources.getUAV(passData.swClusterIndices));
        params.setUAVParameter(17u, ctx.resources.getUAV(passData.swIndirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        const gp::UInt32 occludedGroups = getGroupCount(passData.maxVisibleClusters, kClusterCullGroupSize);
        const gp::UInt32 groupsX = (passData.instanceCount > occludedGroups) ? passData.instanceCount : occludedGroups;
        ctx.cmdList.dispatchComputeShader(groupsX, 2u, 1u);
    }
    ));
}

void DeferredRenderer::addHZBPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const RDGTextureHandle sceneDepth = builder.getBlackboard().get<SceneTextures>().sceneDepth;
    static_cast<void>(addBuildHzbPass(builder, renderer, sceneDepth, "BuildHZB", "HZB", &renderer.m_pendingHzbHistory));
}

}   // namespace gp::renderer
