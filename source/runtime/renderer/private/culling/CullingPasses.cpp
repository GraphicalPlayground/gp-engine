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

#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ResourceEnums.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "execution/RDGHost.hpp"
#include "geometry/ClusterDag.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/Texture.hpp"
#include "scene/RenderScene.hpp"   // IWYU pragma: keep
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <cmath>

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
    RDGBufferHandle dagInstances{};
    RDGBufferHandle indirectCounts{};
    RDGBufferHandle pass1OccludedCount{};
    RDGBufferHandle hzbSpdCounter{};
    RDGBufferHandle clusterIndirectCounts{};
    RDGBufferHandle pass1OccludedClusterCount{};
    RDGBufferHandle clusterStats{};
    RDGBufferHandle swIndirectArgs{};
    gp::UInt32 recordCount{ 0u };
    gp::UInt32 materialCount{ 0u };
    gp::UInt32 dagInstanceCount{ 0u };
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

/// @brief Pass data of `ClusterDagClear` (`ClusterDagTraverse.hlsl:clearQueueCS`).
struct ClusterDagClearPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle outQueueArgs{};
};

/// @brief Pass data of `ClusterDagSeed` (`ClusterDagTraverse.hlsl:seedCS`).
struct ClusterDagSeedPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    ClusterDagTraverseParams params{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGSRVHandle dagInstances{};
    RDGUAVHandle outQueue{};
    RDGUAVHandle outQueueArgs{};
    RDGUAVHandle nextQueueArgs{};
    RDGUAVHandle clusterIndirectCounts{};
    RDGUAVHandle pass1OccludedNodeArgs{};
    RDGUAVHandle dagStats{};
    RDGUAVHandle swIndirectArgs{};
    gp::UInt32 dagInstanceCount{ 0u };
};

/// @brief Pass data of one BFS level of `ClusterDagTraverse` (`ClusterDagTraverse.hlsl:traverseNodeCS`).
struct ClusterDagTraversePassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    ClusterDagTraverseParams params{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle hzb{};
    RDGBufferHandle inQueueArgsBuf{};
    RDGSRVHandle inQueue{};
    RDGSRVHandle inQueueArgs{};
    RDGSRVHandle worldFromLocal{};
    RDGSRVHandle clusterNodes{};
    RDGSRVHandle clusterGroups{};
    RDGSRVHandle meshlets{};
    RDGSRVHandle meshletBounds{};
    RDGSRVHandle clusterSourceGroups{};
    RDGUAVHandle outQueue{};
    RDGUAVHandle outQueueArgs{};
    RDGUAVHandle pass1OccludedNodes{};
    RDGUAVHandle pass1OccludedNodeArgs{};
    RDGUAVHandle visibleClusters{};
    RDGUAVHandle clusterIndirectArgs{};
    RDGUAVHandle clusterIndirectCounts{};
    RDGUAVHandle dagStats{};
    RDGUAVHandle swClusterIndices{};
    RDGUAVHandle swIndirectArgs{};
    RDGUAVHandle disoccludedClusterArgs{};
    RDGSRVHandle clusterPageFixups{};
    RDGSRVHandle pageResidencyTable{};
    RDGUAVHandle pageFeedbackRing{};
    RDGUAVHandle disoccludedSwClusterIndices{};
    bool isPersistent{ false };
};

/// @brief Pass data of the non-blocking GPU stats copy (`ClusterDagStatsReadback`).
struct ClusterDagStatsReadbackPassData
{
    RDGBufferHandle dstReadback{};
    RDGBufferHandle clusterStats{};
    RDGBufferHandle clusterIndirectCounts{};
    RDGBufferHandle swIndirectArgs{};
};

/// @brief Packed GPU readback layout matching `ClusterDagStatsReadback` (traverse counters, then HW and SW counts).
struct ClusterDagStatsReadbackPayload
{
    ClusterDagTraverseStats traverse{};
    gp::UInt32 hwClusters{ 0u };
    gp::UInt32 swClusters{ 0u };
};

static_assert(sizeof(ClusterDagStatsReadbackPayload) == sizeof(ClusterDagTraverseStats) + 2u * sizeof(gp::UInt32));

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
        const gp::Float32 len = gp::math::sqrt(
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

/// @brief Builds `ClusterDagTraverseParams` for Pass 1 or Pass 2 DAG BFS traversal.
[[nodiscard]] ClusterDagTraverseParams buildClusterDagTraverseParams(
    const gp::Float32 (&cullVP)[16],
    const gp::Float32 (&hzbVP)[16],
    const gp::Float32 (&cameraPos)[3],
    const gp::Float32 tanHalfFov,
    const gp::UInt32 viewWidth,
    const gp::UInt32 viewHeight,
    const gp::UInt32 hzbWidth,
    const gp::UInt32 hzbHeight,
    const gp::UInt32 hzbMipCount,
    const gp::Float32 maxPixelsPerEdge,
    const gp::UInt32 maxQueueItems,
    const gp::UInt32 dagInstanceCount,
    const gp::UInt32 maxVisibleClusters,
    const ClusterCullFlags cullFlags,
    const bool isPass2
) noexcept
{
    ClusterDagTraverseParams params{};
    gp::memory::copyMemory(params.viewProj, cullVP, sizeof(params.viewProj));
    gp::memory::copyMemory(params.hzbViewProj, hzbVP, sizeof(params.hzbViewProj));
    extractFrustumPlanes(cullVP, params.frustumPlanes);
    params.cameraPosition[0] = cameraPos[0];
    params.cameraPosition[1] = cameraPos[1];
    params.cameraPosition[2] = cameraPos[2];
    params.viewportSize[0] = static_cast<gp::Float32>(viewWidth);
    params.viewportSize[1] = static_cast<gp::Float32>(viewHeight);
    params.viewportSize[2] = static_cast<gp::Float32>(hzbWidth);
    params.viewportSize[3] = static_cast<gp::Float32>(hzbHeight);
    const gp::Float32 projScale =
        (tanHalfFov > 1e-4f && viewHeight > 0u) ? (static_cast<gp::Float32>(viewHeight) / (2.0f * tanHalfFov)) : 500.0f;
    params.lodParams[0] = projScale;
    params.lodParams[1] = (maxPixelsPerEdge > 0.05f) ? maxPixelsPerEdge : 0.05f;
    params.queueLimits[0] = maxQueueItems;
    params.queueLimits[1] = dagInstanceCount;
    params.cullFlags[0] = static_cast<gp::UInt32>(cullFlags);
    params.cullFlags[1] = (hzbMipCount > 0u) ? (hzbMipCount - 1u) : 0u;
    params.cullFlags[2] = maxVisibleClusters;
    params.cullFlags[3] = isPass2 ? 1u : 0u;
    return params;
}

/// @brief Adds `kClusterDagMaxBfsDepth` ping-pong indirect BFS passes (`Clear` + `Traverse`) for Pass 1 or Pass 2.
void addClusterDagBfsPasses(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle clearPipeline,
    const PipelineHandle traversePipeline,
    const ShaderAssetHandle clearShader,
    const ShaderAssetHandle traverseShader,
    gp::rhi::pipeline::SamplerState* const pointClampSampler,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const RDGTextureHandle hzb,
    const ClusterDagTraverseParams& params,
    const bool isPass2
) noexcept
{
    constexpr gp::UInt32 kQueueItemStride = static_cast<gp::UInt32>(sizeof(ClusterDagQueueItem));
    constexpr gp::UInt32 kClusterIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
    constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));

    for (gp::UInt32 step = 0u; step < kClusterDagMaxBfsDepth; ++step)
    {
        const bool fromOcc = isPass2 && (step == 0u);
        const bool aToB = (step % 2u) == 0u;
        const RDGBufferHandle inQueue =
            fromOcc ? culling.pass1OccludedNodes : (aToB ? culling.dagQueueA : culling.dagQueueB);
        const RDGBufferHandle inQueueArgs =
            fromOcc ? culling.pass1OccludedNodeArgs : (aToB ? culling.dagQueueArgsA : culling.dagQueueArgsB);
        const RDGBufferHandle outQueue = aToB ? culling.dagQueueB : culling.dagQueueA;
        const RDGBufferHandle outQueueArgs = aToB ? culling.dagQueueArgsB : culling.dagQueueArgsA;
        // When `fromOcc` reads `pass1OccludedNodes` as SRV, bind `dagQueueA` / `dagQueueArgsA` to unused Pass 2
        // occluded UAV slots so RDG never sees SRV + UAV aliasing on the same buffer.
        const RDGBufferHandle occOutNodes = fromOcc ? culling.dagQueueA : culling.pass1OccludedNodes;
        const RDGBufferHandle occOutArgs = fromOcc ? culling.dagQueueArgsA : culling.pass1OccludedNodeArgs;

        static_cast<void>(builder.addPass<ClusterDagClearPassData>(
            isPass2 ? "ClusterDagClearPass2" : "ClusterDagClearPass1",
            RDGPassFlags::Compute,
            [&passResources, shadedView, clearPipeline, clearShader, outQueueArgs](
                RDGPassBuilder& passBuilder, ClusterDagClearPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(outQueueArgs, ResourceAccess::UAVCompute));
            passData.resources = passResources;
            passData.view = shadedView;
            passData.pipeline = clearPipeline;
            passData.computeShader = clearShader;
            passData.outQueueArgs = passBuilder.createUAV(
                outQueueArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
        },
            [](const RDGPassExecutionContext& ctx, const ClusterDagClearPassData& passData) -> void
        {
            if (passData.view == nullptr || !passData.pipeline.isValid() || passData.resources.pipelines == nullptr ||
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
            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
            sp.setUAVParameter(0u, ctx.resources.getUAV(passData.outQueueArgs));
            ctx.cmdList.setBatchedShaderParameters(shader, sp);
            ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
        }
        ));

        static_cast<void>(builder.addPass<ClusterDagTraversePassData>(
            isPass2 ? "ClusterDagTraversePass2" : "ClusterDagTraversePass1",
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [&passResources,
             shadedView,
             &culling,
             hzb,
             params,
             traversePipeline,
             traverseShader,
             pointClampSampler,
             inQueue,
             inQueueArgs,
             outQueue,
             outQueueArgs,
             occOutNodes,
             occOutArgs](RDGPassBuilder& passBuilder, ClusterDagTraversePassData& passData) -> void
        {
            const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
            static_cast<void>(passBuilder.readTexture(hzb, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(inQueue, ResourceAccess::SRVCompute));
            static_cast<void>(
                passBuilder.readBuffer(inQueueArgs, ResourceAccess::IndirectArgs | ResourceAccess::SRVCompute)
            );
            static_cast<void>(passBuilder.readBuffer(worldFromLocal, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.clusterNodes, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.clusterGroups, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.meshletBounds, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.clusterSourceGroups, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.writeBuffer(outQueue, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(outQueueArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(occOutNodes, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(occOutArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.visibleClusters, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.swClusterIndices, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.disoccludedClusterArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.clusterPageFixups, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.pageResidencyTable, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.pageFeedbackRing, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.disoccludedSwClusterIndices, ResourceAccess::UAVCompute));

            passData.resources = passResources;
            passData.view = shadedView;
            passData.params = params;
            passData.pipeline = traversePipeline;
            passData.computeShader = traverseShader;
            passData.pointClampSampler = pointClampSampler;
            passData.hzb = hzb;
            passData.inQueueArgsBuf = inQueueArgs;
            passData.inQueue =
                passBuilder.createSRV(inQueue, makeStructuredBufferSRVDesc(kQueueItemStride, culling.maxDagQueueItems));
            passData.inQueueArgs = passBuilder.createSRV(
                inQueueArgs, makeStructuredBufferSRVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
            passData.worldFromLocal = passBuilder.createSRV(
                worldFromLocal,
                makeStructuredBufferSRVDesc(
                    GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity
                )
            );
            passData.clusterNodes = passBuilder.createSRV(
                culling.clusterNodes,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterNode), culling.clusterNodeCapacity
                )
            );
            passData.clusterGroups = passBuilder.createSRV(
                culling.clusterGroups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterGroup), culling.clusterGroupCapacity
                )
            );
            passData.meshlets = passBuilder.createSRV(
                culling.meshlets,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity
                )
            );
            passData.meshletBounds = passBuilder.createSRV(
                culling.meshletBounds,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::MeshletBounds), culling.meshletCapacity
                )
            );
            passData.clusterSourceGroups = passBuilder.createSRV(
                culling.clusterSourceGroups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterSourceGroup), culling.meshletCapacity
                )
            );
            passData.outQueue = passBuilder.createUAV(
                outQueue, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
            );
            passData.outQueueArgs = passBuilder.createUAV(
                outQueueArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
            passData.pass1OccludedNodes = passBuilder.createUAV(
                occOutNodes, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
            );
            passData.pass1OccludedNodeArgs = passBuilder.createUAV(
                occOutArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
            passData.visibleClusters = passBuilder.createUAV(
                culling.visibleClusters,
                makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
            );
            passData.clusterIndirectArgs = passBuilder.createUAV(
                culling.clusterIndirectArgs,
                makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
            );
            passData.clusterIndirectCounts = passBuilder.createUAV(
                culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterCullCountSlotCount)
            );
            passData.dagStats = passBuilder.createUAV(
                culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount)
            );
            passData.swClusterIndices = passBuilder.createUAV(
                culling.swClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
            );
            passData.swIndirectArgs = passBuilder.createUAV(
                culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
            );
            passData.disoccludedClusterArgs = passBuilder.createUAV(
                culling.disoccludedClusterArgs,
                makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
            );
            passData.clusterPageFixups = passBuilder.createSRV(
                culling.clusterPageFixups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
                )
            );
            passData.pageResidencyTable = passBuilder.createSRV(
                culling.pageResidencyTable,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(PageResidencyEntry)), culling.pageResidencyCapacity
                )
            );
            passData.pageFeedbackRing = passBuilder.createUAV(
                culling.pageFeedbackRing,
                gp::rhi::view::ViewDesc::createBufferUAV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
            );
            passData.disoccludedSwClusterIndices = passBuilder.createUAV(
                culling.disoccludedSwClusterIndices,
                makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
            );
            passData.isPersistent = false;
        },
            [](const RDGPassExecutionContext& ctx, const ClusterDagTraversePassData& passData) -> void
        {
            if (passData.view == nullptr || !passData.pipeline.isValid() || passData.resources.pipelines == nullptr ||
                passData.resources.shaders == nullptr)
            {
                return;
            }
            gp::rhi::pipeline::ComputePipelineState* const pipeline =
                passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
            gp::rhi::shader::ComputeShader* const shader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
            gp::rhi::resource::Buffer* const argsBuf = ctx.resources.getBuffer(passData.inQueueArgsBuf);
            if (pipeline == nullptr || shader == nullptr || argsBuf == nullptr)
            {
                return;
            }

            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
            sp.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
            sp.setShaderSampler(2u, passData.pointClampSampler);
            sp.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.inQueue));
            sp.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.inQueueArgs));
            sp.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.worldFromLocal));
            sp.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.clusterNodes));
            sp.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.clusterGroups));
            sp.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.meshlets));
            sp.setShaderResourceViewParameter(9u, ctx.resources.getSRV(passData.meshletBounds));
            sp.setShaderResourceViewParameter(10u, ctx.resources.getSRV(passData.clusterSourceGroups));
            sp.setUAVParameter(11u, ctx.resources.getUAV(passData.outQueue));
            sp.setUAVParameter(12u, ctx.resources.getUAV(passData.outQueueArgs));
            sp.setUAVParameter(13u, ctx.resources.getUAV(passData.pass1OccludedNodes));
            sp.setUAVParameter(14u, ctx.resources.getUAV(passData.pass1OccludedNodeArgs));
            sp.setUAVParameter(15u, ctx.resources.getUAV(passData.visibleClusters));
            sp.setUAVParameter(16u, ctx.resources.getUAV(passData.clusterIndirectArgs));
            sp.setUAVParameter(17u, ctx.resources.getUAV(passData.clusterIndirectCounts));
            sp.setUAVParameter(18u, ctx.resources.getUAV(passData.dagStats));
            sp.setUAVParameter(19u, ctx.resources.getUAV(passData.swClusterIndices));
            sp.setUAVParameter(20u, ctx.resources.getUAV(passData.swIndirectArgs));
            sp.setUAVParameter(21u, ctx.resources.getUAV(passData.disoccludedClusterArgs));
            sp.setShaderResourceViewParameter(22u, ctx.resources.getSRV(passData.clusterPageFixups));
            sp.setShaderResourceViewParameter(23u, ctx.resources.getSRV(passData.pageResidencyTable));
            sp.setUAVParameter(24u, ctx.resources.getUAV(passData.pageFeedbackRing));
            sp.setUAVParameter(25u, ctx.resources.getUAV(passData.disoccludedSwClusterIndices));
            ctx.cmdList.setBatchedShaderParameters(shader, sp);
            if (passData.isPersistent)
            {
                constexpr gp::UInt32 kPersistentDagWorkgroups = 128u;
                ctx.cmdList.dispatchComputeShader(kPersistentDagWorkgroups, 1u, 1u);
            }
            else
            {
                ctx.cmdList.dispatchIndirectComputeShader(argsBuf, 0u);
            }
        }
        ));
    }
}

/// @brief Records a single persistent-threads Cluster DAG traversal pass (`NG-401`), replacing 12 indirect BFS
///        dispatches and eliminating 11 GPU pipeline barriers per cull pass.
void addClusterDagPersistentPass(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle persistentPipeline,
    const ShaderAssetHandle persistentShader,
    gp::rhi::pipeline::SamplerState* const pointClampSampler,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const RDGTextureHandle hzb,
    const ClusterDagTraverseParams& params,
    const bool isPass2
) noexcept
{
    constexpr gp::UInt32 kQueueItemStride = static_cast<gp::UInt32>(sizeof(ClusterDagQueueItem));
    constexpr gp::UInt32 kClusterIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
    constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));

    // In persistent mode `gOutQueue` / `gOutQueueArgs` act as the single globallycoherent work queue;
    // `persistentTraverseCS` does not reference `gInQueue` / `gInQueueArgs`, so DXC strips bindings 3 and 4 from the
    // reflected descriptor layout.
    const RDGBufferHandle workQueue = isPass2 ? culling.pass1OccludedNodes : culling.dagQueueA;
    const RDGBufferHandle workQueueState = isPass2 ? culling.pass1OccludedNodeArgs : culling.dagQueueArgsA;
    const RDGBufferHandle occOutNodes = isPass2 ? culling.dagQueueA : culling.pass1OccludedNodes;
    const RDGBufferHandle occOutArgs = isPass2 ? culling.dagQueueArgsA : culling.pass1OccludedNodeArgs;

    static_cast<void>(builder.addPass<ClusterDagTraversePassData>(
        isPass2 ? "ClusterDagPersistentPass2" : "ClusterDagPersistentPass1",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [&passResources,
         shadedView,
         &culling,
         hzb,
         params,
         persistentPipeline,
         persistentShader,
         pointClampSampler,
         workQueue,
         workQueueState,
         occOutNodes,
         occOutArgs](RDGPassBuilder& passBuilder, ClusterDagTraversePassData& passData) -> void
    {
        const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
        static_cast<void>(passBuilder.readTexture(hzb, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(worldFromLocal, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterNodes, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterGroups, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshletBounds, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterSourceGroups, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(workQueue, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(workQueueState, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(occOutNodes, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(occOutArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.visibleClusters, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swClusterIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedClusterArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterPageFixups, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.pageResidencyTable, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pageFeedbackRing, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedSwClusterIndices, ResourceAccess::UAVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        passData.params = params;
        passData.pipeline = persistentPipeline;
        passData.computeShader = persistentShader;
        passData.pointClampSampler = pointClampSampler;
        passData.hzb = hzb;
        passData.worldFromLocal = passBuilder.createSRV(
            worldFromLocal,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
        );
        passData.clusterNodes = passBuilder.createSRV(
            culling.clusterNodes,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterNode), culling.clusterNodeCapacity
            )
        );
        passData.clusterGroups = passBuilder.createSRV(
            culling.clusterGroups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterGroup), culling.clusterGroupCapacity
            )
        );
        passData.meshlets = passBuilder.createSRV(
            culling.meshlets,
            makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
        );
        passData.meshletBounds = passBuilder.createSRV(
            culling.meshletBounds,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::MeshletBounds), culling.meshletCapacity
            )
        );
        passData.clusterSourceGroups = passBuilder.createSRV(
            culling.clusterSourceGroups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterSourceGroup), culling.meshletCapacity
            )
        );
        passData.outQueue =
            passBuilder.createUAV(workQueue, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems));
        passData.outQueueArgs = passBuilder.createUAV(
            workQueueState, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.pass1OccludedNodes =
            passBuilder.createUAV(occOutNodes, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems));
        passData.pass1OccludedNodeArgs =
            passBuilder.createUAV(occOutArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount));
        passData.visibleClusters = passBuilder.createUAV(
            culling.visibleClusters,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
        );
        passData.clusterIndirectArgs = passBuilder.createUAV(
            culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
        );
        passData.clusterIndirectCounts = passBuilder.createUAV(
            culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterCullCountSlotCount)
        );
        passData.dagStats = passBuilder.createUAV(
            culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount)
        );
        passData.swClusterIndices = passBuilder.createUAV(
            culling.swClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
        );
        passData.swIndirectArgs = passBuilder.createUAV(
            culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
        );
        passData.disoccludedClusterArgs = passBuilder.createUAV(
            culling.disoccludedClusterArgs,
            makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
        );
        passData.clusterPageFixups = passBuilder.createSRV(
            culling.clusterPageFixups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
            )
        );
        passData.pageResidencyTable = passBuilder.createSRV(
            culling.pageResidencyTable,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(PageResidencyEntry)), culling.pageResidencyCapacity
            )
        );
        passData.pageFeedbackRing = passBuilder.createUAV(
            culling.pageFeedbackRing,
            gp::rhi::view::ViewDesc::createBufferUAV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
        );
        passData.disoccludedSwClusterIndices = passBuilder.createUAV(
            culling.disoccludedSwClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
        );
        passData.isPersistent = true;
    },
        [](const RDGPassExecutionContext& ctx, const ClusterDagTraversePassData& passData) -> void
    {
        if (passData.view == nullptr || !passData.pipeline.isValid() || passData.resources.pipelines == nullptr ||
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

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
        sp.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
        sp.setShaderSampler(2u, passData.pointClampSampler);
        sp.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.worldFromLocal));
        sp.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.clusterNodes));
        sp.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.clusterGroups));
        sp.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.meshlets));
        sp.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.meshletBounds));
        sp.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.clusterSourceGroups));
        sp.setUAVParameter(9u, ctx.resources.getUAV(passData.outQueue));
        sp.setUAVParameter(10u, ctx.resources.getUAV(passData.outQueueArgs));
        sp.setUAVParameter(11u, ctx.resources.getUAV(passData.pass1OccludedNodes));
        sp.setUAVParameter(12u, ctx.resources.getUAV(passData.pass1OccludedNodeArgs));
        sp.setUAVParameter(13u, ctx.resources.getUAV(passData.visibleClusters));
        sp.setUAVParameter(14u, ctx.resources.getUAV(passData.clusterIndirectArgs));
        sp.setUAVParameter(15u, ctx.resources.getUAV(passData.clusterIndirectCounts));
        sp.setUAVParameter(16u, ctx.resources.getUAV(passData.dagStats));
        sp.setUAVParameter(17u, ctx.resources.getUAV(passData.swClusterIndices));
        sp.setUAVParameter(18u, ctx.resources.getUAV(passData.swIndirectArgs));
        sp.setUAVParameter(19u, ctx.resources.getUAV(passData.disoccludedClusterArgs));
        sp.setShaderResourceViewParameter(20u, ctx.resources.getSRV(passData.clusterPageFixups));
        sp.setShaderResourceViewParameter(21u, ctx.resources.getSRV(passData.pageResidencyTable));
        sp.setUAVParameter(22u, ctx.resources.getUAV(passData.pageFeedbackRing));
        sp.setUAVParameter(23u, ctx.resources.getUAV(passData.disoccludedSwClusterIndices));
        ctx.cmdList.setBatchedShaderParameters(shader, sp);
        constexpr gp::UInt32 kPersistentDagWorkgroups = 128u;
        ctx.cmdList.dispatchComputeShader(kPersistentDagWorkgroups, 1u, 1u);
    }
    ));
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

    // Non-blocking ring-buffered GPU stats readback from `kDagStatsReadbackSlots` frames ago (already retired).
    const gp::UInt32 readbackSlot = renderer.m_dagStatsFrameCursor % DeferredRenderer::kDagStatsReadbackSlots;
    if (renderer.m_dagStatsReadbackWritten[readbackSlot] && renderer.m_dagStatsReadback[readbackSlot].isValid())
    {
        gp::rhi::command::CommandListImmediate& immCmdList = gp::rhi::command::getImmediateCommandList();
        void* const mapped = immCmdList.lockBuffer(
            renderer.m_dagStatsReadback[readbackSlot].get(),
            0u,
            static_cast<gp::UInt32>(sizeof(ClusterDagStatsReadbackPayload)),
            gp::rhi::resource::ResourceLockMode::ReadOnly
        );
        if (mapped != nullptr)
        {
            ClusterDagStatsReadbackPayload payload{};
            gp::memory::copyMemory(&payload, mapped, sizeof(payload));
            immCmdList.unlockBuffer(renderer.m_dagStatsReadback[readbackSlot].get());
            renderer.m_clusterDagStats.traverse = payload.traverse;
            renderer.m_clusterDagStats.hwClusters = payload.hwClusters;
            renderer.m_clusterDagStats.swClusters = payload.swClusters;
            renderer.m_clusterDagStats.isActive = true;
        }
        renderer.m_dagStatsReadbackWritten[readbackSlot] = false;
    }

    // GPU Scene: mirror the host's scene (via dirty ranges, auto-growing past 4096), run LOD selection, then size
    // indirect buffers.
    GpuScene& gpuScene = *renderer.m_gpuScene;
    const bool hasGpuScene = gpuScene.initialize();
    bool wantsClusterDag = false;
    if (hasGpuScene && shadedView != nullptr)
    {
        gpuScene.sync(*shadedView->scene, *shadedView->resources);
        wantsClusterDag = settings.enableClusterRasterization && settings.useClusterDag &&
                          gpuScene.hasAllClusterDags() && settings.shaders.clusterDagClearQueueCS.isValid() &&
                          settings.shaders.clusterDagSeedCS.isValid() &&
                          settings.shaders.clusterDagTraverseCS.isValid();
        const gp::Float32* const lodCameraPos = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                    ? renderer.m_frozenCullCameraPos
                                                    : shadedView->cameraPosition;
        const gp::Float32 lodTanHalfFov = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                              ? renderer.m_frozenTanHalfFov
                                              : shadedView->tanHalfFov;
        // When continuous Cluster DAG traversal is active, keep `instanceData.vertexOffsets` anchored at LOD 0
        // because all DAG clusters index directly into LOD 0's fetch-reordered GPU vertex streams.
        gpuScene.updateLodSelection(
            *shadedView->scene,
            *shadedView->resources,
            lodCameraPos,
            lodTanHalfFov,
            viewData.height,
            settings.lodErrorThresholdPx,
            wantsClusterDag ? false : settings.enableClusterLod,
            wantsClusterDag ? 0 : settings.forcedClusterLod
        );
    }
    const gp::UInt32 instanceCount = (hasGpuScene && shadedView != nullptr) ? gpuScene.getInstanceCount() : 0u;
    const gp::UInt32 recordCount = hasGpuScene ? gpuScene.getDirtyCount() : 0u;
    const gp::UInt32 materialUploadCount =
        (hasGpuScene && gpuScene.hasDirtyMaterials()) ? gpuScene.getMaterialCount() : 0u;
    const gp::UInt32 dagInstanceCount = (hasGpuScene && shadedView != nullptr) ? gpuScene.getDagInstanceCount() : 0u;
    const gp::UInt32 dagInstanceUploadCount =
        (hasGpuScene && gpuScene.hasDirtyDagInstances()) ? gpuScene.getDagInstanceCount() : 0u;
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
            // Shared by flat culling and DAG traversal: size it for the larger counter set.
            gp::math::max(kClusterCullStatsCounterCount, kClusterDagStatsCounterCount) *
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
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
    const RDGBufferHandle disoccludedSwClusterIndices = builder.createBuffer(
        "DisoccludedSwClusterIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "DisoccludedSwClusterIndices",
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
    culling.disoccludedSwClusterIndices = disoccludedSwClusterIndices;
    culling.swIndirectArgs = swIndirectArgs;
    culling.maxVisibleClusters = maxVisibleClusters;
    culling.indirectViewStride = indirectViewStride;
    culling.gpuSceneCapacity = gpuSceneCapacity;
    culling.materialTableCapacity = materialTableCapacity;
    if (hasGpuScene)
    {
        const bool isNew = gpuScene.consumeIsNew();
        const bool isMaterialTableNew = gpuScene.consumeIsMaterialTableNew();
        const bool isDagInstancesNew = gpuScene.consumeIsDagInstanceBufferNew();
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
        culling.dagInstances = builder.importExternalBuffer(
            "GpuSceneDagInstances",
            gpuScene.getDagInstanceBuffer(),
            isDagInstancesNew ? ResourceAccess::Discard : ResourceAccess::SRVCompute,
            ResourceAccess::SRVCompute
        );
        culling.dagInstanceCount = dagInstanceCount;
        const RDGBufferHandle upload = builder.importExternalBuffer(
            "GpuSceneUpload",
            gpuScene.getUploadBuffer(),
            isNew ? ResourceAccess::Discard : ResourceAccess::SRVCompute,
            ResourceAccess::SRVCompute
        );

        // Wave 0: dirty instances -> upload buffer, dirty GPU material table -> material buffer, zero indirect counts.
        const RDGBufferHandle materialTable = culling.materialTable;
        const RDGBufferHandle dagInstances = culling.dagInstances;
        static_cast<void>(builder.addPass<SceneUploadPassData>(
            "SceneUpload",
            RDGPassFlags::Copy,
            [&gpuScene,
             upload,
             materialTable,
             dagInstances,
             indirectDrawCounts,
             pass1OccludedCount,
             hzbSpdCounter,
             clusterIndirectCounts,
             pass1OccludedClusterCount,
             clusterStats,
             swIndirectArgs,
             recordCount,
             materialUploadCount,
             dagInstanceUploadCount](RDGPassBuilder& passBuilder, SceneUploadPassData& passData) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(upload, ResourceAccess::CopyDest));
            static_cast<void>(passBuilder.writeBuffer(materialTable, ResourceAccess::CopyDest));
            if (dagInstances.isValid() && dagInstanceUploadCount > 0u)
            {
                static_cast<void>(passBuilder.writeBuffer(dagInstances, ResourceAccess::CopyDest));
            }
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
            passData.dagInstances = dagInstances;
            passData.indirectCounts = indirectDrawCounts;
            passData.pass1OccludedCount = pass1OccludedCount;
            passData.hzbSpdCounter = hzbSpdCounter;
            passData.clusterIndirectCounts = clusterIndirectCounts;
            passData.pass1OccludedClusterCount = pass1OccludedClusterCount;
            passData.clusterStats = clusterStats;
            passData.swIndirectArgs = swIndirectArgs;
            passData.recordCount = recordCount;
            passData.materialCount = materialUploadCount;
            passData.dagInstanceCount = dagInstanceUploadCount;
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
                    gp::memory::setMemory(mappedCounts, 0, kCountsBytes);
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
                    gp::memory::setMemory(mappedOccludedCount, 0, kCountBytes);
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
                    gp::memory::setMemory(mappedCounter, 0, kCounterBytes);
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
                    gp::memory::copyMemory(mapped, initialCounts, kClusterCountsBytes);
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
                    gp::memory::setMemory(mapped, 0, kCountBytes);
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
                    gp::memory::setMemory(mapped, 0, kStatsBytes);
                    ctx.cmdList.unlockBuffer(statsBuffer);
                }
            }

            if (gp::rhi::resource::Buffer* const swArgsBuffer = ctx.resources.getBuffer(passData.swIndirectArgs);
                swArgsBuffer != nullptr)
            {
                const gp::UInt32 initialSwArgs[kSwClusterIndirectArgsUintCount] = { 0u, 1u, 1u, 0u, 1u, 1u };
                void* const mapped = ctx.cmdList.lockBuffer(
                    swArgsBuffer, 0u, sizeof(initialSwArgs), gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mapped != nullptr)
                {
                    gp::memory::copyMemory(mapped, initialSwArgs, sizeof(initialSwArgs));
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

            if (passData.dagInstanceCount > 0u)
            {
                gp::rhi::resource::Buffer* const dagBuffer = ctx.resources.getBuffer(passData.dagInstances);
                if (dagBuffer != nullptr)
                {
                    ClusterDagInstanceRecord* const dagRecords =
                        static_cast<ClusterDagInstanceRecord*>(ctx.cmdList.lockBuffer(
                            dagBuffer,
                            0u,
                            passData.dagInstanceCount * static_cast<gp::UInt32>(sizeof(ClusterDagInstanceRecord)),
                            gp::rhi::resource::ResourceLockMode::WriteOnly
                        ));
                    if (dagRecords != nullptr)
                    {
                        passData.scene->writeDagInstances(dagRecords);
                        ctx.cmdList.unlockBuffer(dagBuffer);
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
            const gp::Float32(&cullVP)[16] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                 ? renderer.m_frozenCullViewProj
                                                 : shadedView->viewProjection;
            gp::memory::copyMemory(passData.unjitteredViewProj, cullVP, sizeof(passData.unjitteredViewProj));
        }
        gp::memory::copyMemory(passData.hzbViewProj, prevUnjitteredVP, sizeof(passData.hzbViewProj));
        gp::memory::copyMemory(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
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
        passData.enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && !settings.freezeCulling &&
                             hasValidHzbHistory && (shadedView != nullptr) && shadedView->hasPrevViewProjection;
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
        gp::memory::copyMemory(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
        gp::memory::copyMemory(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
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
        gp::rhi::resource::Buffer* const clusterNodes = pool.getBuffer(GeometryArena::ClusterNode);
        gp::rhi::resource::Buffer* const clusterGroups = pool.getBuffer(GeometryArena::ClusterGroup);
        gp::rhi::resource::Buffer* const clusterSourceGroups = pool.getBuffer(GeometryArena::ClusterSourceGroup);
        gp::rhi::resource::Buffer* const clusterPageFixups = pool.getBuffer(GeometryArena::ClusterPageFixup);
        if (clusterNodes != nullptr && clusterGroups != nullptr && clusterSourceGroups != nullptr)
        {
            culling.clusterNodes = builder.importExternalBuffer(
                "GeometryPool.ClusterNode", clusterNodes, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            culling.clusterGroups = builder.importExternalBuffer(
                "GeometryPool.ClusterGroup", clusterGroups, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            culling.clusterSourceGroups = builder.importExternalBuffer(
                "GeometryPool.ClusterSourceGroup",
                clusterSourceGroups,
                ResourceAccess::SRVCompute,
                ResourceAccess::SRVCompute
            );
            if (clusterPageFixups != nullptr)
            {
                culling.clusterPageFixups = builder.importExternalBuffer(
                    "GeometryPool.ClusterPageFixup",
                    clusterPageFixups,
                    ResourceAccess::SRVCompute,
                    ResourceAccess::SRVCompute
                );
                culling.clusterPageFixupCapacity = culling.meshletCapacity;
            }
            culling.clusterNodeCapacity = static_cast<gp::UInt32>(
                clusterNodes->getSize() / GeometryPool::getArenaStride(GeometryArena::ClusterNode)
            );
            culling.clusterGroupCapacity = static_cast<gp::UInt32>(
                clusterGroups->getSize() / GeometryPool::getArenaStride(GeometryArena::ClusterGroup)
            );
        }

        // NG-304 / NG-305: Import `GeometryPagePool` and active `PageStreamingManager` feedback ring when available.
        const GeometryPagePool& pagePool = shadedView->resources->getPagePool();
        PageStreamingManager* const pageStreamer = shadedView->resources->getPageStreamingManager();
        if (pagePool.isValid())
        {
            culling.pagePoolBuffer = builder.importExternalBuffer(
                "GeometryPagePool.Pages",
                pagePool.getPageBuffer(),
                ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsNonPixel,
                ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsNonPixel
            );
            culling.pageResidencyTable = builder.importExternalBuffer(
                "GeometryPagePool.Residency",
                pagePool.getResidencyBuffer(),
                ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsNonPixel,
                ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsNonPixel
            );
            culling.pageResidencyCapacity = pagePool.getStats().maxVirtualPages;
        }
        if (pageStreamer != nullptr && pageStreamer->isValid() && pageStreamer->getActiveFeedbackBuffer() != nullptr)
        {
            culling.pageFeedbackRing = builder.importExternalBuffer(
                "PageStreaming.FeedbackRing",
                pageStreamer->getActiveFeedbackBuffer(),
                ResourceAccess::UAVCompute,
                ResourceAccess::UAVCompute
            );
            culling.usePageStreaming = culling.clusterPageFixups.isValid() && culling.pagePoolBuffer.isValid() &&
                                       culling.pageResidencyTable.isValid() && culling.pageFeedbackRing.isValid();
        }
        if (!culling.pageResidencyTable.isValid())
        {
            culling.pageResidencyTable = builder.createBuffer(
                "PageResidencyFallback",
                gp::rhi::resource::BufferCreateDesc::createStructured(
                    "PageResidencyFallback",
                    static_cast<gp::UInt32>(sizeof(PageResidencyEntry)),
                    static_cast<gp::UInt32>(sizeof(PageResidencyEntry))
                )
                    .addUsage(gp::rhi::resource::BufferUsageFlags::ShaderResource)
            );
            culling.pageResidencyCapacity = 1u;
        }
        if (!culling.pageFeedbackRing.isValid())
        {
            culling.pageFeedbackRing = builder.createBuffer(
                "PageFeedbackFallback",
                gp::rhi::resource::BufferCreateDesc::createByteAddress("PageFeedbackFallback", 32u, 4u)
                    .addUsage(gp::rhi::resource::BufferUsageFlags::UnorderedAccess)
            );
        }
        if (!culling.pagePoolBuffer.isValid())
        {
            culling.pagePoolBuffer = builder.createBuffer(
                "PagePoolFallback",
                gp::rhi::resource::BufferCreateDesc::createByteAddress("PagePoolFallback", 64u, 4u)
                    .addUsage(gp::rhi::resource::BufferUsageFlags::ShaderResource)
            );
        }
        if (!culling.clusterPageFixups.isValid())
        {
            culling.clusterPageFixups = builder.createBuffer(
                "ClusterPageFixupFallback",
                gp::rhi::resource::BufferCreateDesc::createStructured(
                    "ClusterPageFixupFallback",
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup),
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup)
                )
                    .addUsage(gp::rhi::resource::BufferUsageFlags::ShaderResource)
            );
            culling.clusterPageFixupCapacity = 1u;
        }
        culling.allInstancesHaveMeshlets = gpuScene.hasAllMeshlets();
        culling.useClusterDag = wantsClusterDag && culling.clusterNodes.isValid() && culling.clusterGroups.isValid() &&
                                culling.clusterSourceGroups.isValid() && culling.clusterPageFixups.isValid() &&
                                culling.dagInstances.isValid() && culling.dagInstanceCount > 0u &&
                                culling.meshlets.isValid() && culling.meshletBounds.isValid();
    }

    if (!culling.useClusterDag)
    {
        renderer.m_clusterDagStats.isActive = false;
    }

    // Wave 2b: Continuous GPU Cluster DAG Traversal (Pass 1) when enabled and all scene instances have cooked DAGs;
    // otherwise fall back to discrete per-instance `ClusterCull`.
    if (culling.useClusterDag)
    {
        constexpr gp::UInt32 kQueueItemStride = static_cast<gp::UInt32>(sizeof(ClusterDagQueueItem));
        constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
        const gp::UInt32 maxDagQueueItems = maxVisibleClusters;
        culling.maxDagQueueItems = maxDagQueueItems;
        culling.dagQueueA = builder.createBuffer(
            "ClusterDagQueueA",
            gp::rhi::resource::BufferCreateDesc::create(
                "ClusterDagQueueA", maxDagQueueItems * kQueueItemStride, kQueueItemStride, kStructuredRW
            )
        );
        culling.dagQueueB = builder.createBuffer(
            "ClusterDagQueueB",
            gp::rhi::resource::BufferCreateDesc::create(
                "ClusterDagQueueB", maxDagQueueItems * kQueueItemStride, kQueueItemStride, kStructuredRW
            )
        );
        culling.dagQueueArgsA = builder.createBuffer(
            "ClusterDagQueueArgsA",
            gp::rhi::resource::BufferCreateDesc::create(
                "ClusterDagQueueArgsA", kClusterDagQueueArgsUintCount * kUintStride, kUintStride, kIndirectRW
            )
        );
        culling.dagQueueArgsB = builder.createBuffer(
            "ClusterDagQueueArgsB",
            gp::rhi::resource::BufferCreateDesc::create(
                "ClusterDagQueueArgsB", kClusterDagQueueArgsUintCount * kUintStride, kUintStride, kIndirectRW
            )
        );
        culling.pass1OccludedNodes = builder.createBuffer(
            "ClusterDagPass1OccludedNodes",
            gp::rhi::resource::BufferCreateDesc::create(
                "ClusterDagPass1OccludedNodes", maxDagQueueItems * kQueueItemStride, kQueueItemStride, kStructuredRW
            )
        );
        culling.pass1OccludedNodeArgs = builder.createBuffer(
            "ClusterDagPass1OccludedNodeArgs",
            gp::rhi::resource::BufferCreateDesc::create(
                "ClusterDagPass1OccludedNodeArgs", kClusterDagQueueArgsUintCount * kUintStride, kUintStride, kIndirectRW
            )
        );

        const gp::Float32(&cullVP)[16] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                             ? renderer.m_frozenCullViewProj
                                             : shadedView->viewProjection;
        const gp::Float32(&cullCamPos)[3] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                ? renderer.m_frozenCullCameraPos
                                                : shadedView->cameraPosition;
        const gp::Float32 cullTanHalfFov = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                               ? renderer.m_frozenTanHalfFov
                                               : shadedView->tanHalfFov;
        ClusterCullFlags dagCullFlags = ClusterCullFlags::None;
        if (settings.enableGPUCulling)
        {
            if (settings.enableClusterFrustumCull)
            {
                dagCullFlags |= ClusterCullFlags::Frustum;
            }
            if (settings.enableClusterConeCull)
            {
                dagCullFlags |= ClusterCullFlags::NormalCone;
            }
            if (settings.enableClusterSubpixelCull)
            {
                dagCullFlags |= ClusterCullFlags::Subpixel;
            }
            if (settings.enableHZBOcclusion && !settings.freezeCulling && hasValidHzbHistory &&
                shadedView->hasPrevViewProjection)
            {
                dagCullFlags |= ClusterCullFlags::HZB;
            }
        }
        if (viewData.useSwRaster)
        {
            dagCullFlags |= ClusterCullFlags::SplitSwRaster;
        }
        if (culling.usePageStreaming)
        {
            dagCullFlags |= ClusterCullFlags::PageStreaming;
            shadedView->resources->getPageStreamingManager()->markFeedbackSlotActive();
        }

        const bool usePersistentDag = settings.usePersistentDagTraversal &&
                                      renderer.m_clusterDagPersistentPipeline.isValid() &&
                                      settings.shaders.clusterDagPersistentCS.isValid();
        ClusterDagTraverseParams pass1Params = buildClusterDagTraverseParams(
            cullVP,
            prevUnjitteredVP,
            cullCamPos,
            cullTanHalfFov,
            viewData.width,
            viewData.height,
            hzbWidth,
            hzbHeight,
            hzbMipCount,
            settings.clusterDagMaxPixelsPerEdge,
            maxDagQueueItems,
            culling.dagInstanceCount,
            maxVisibleClusters,
            dagCullFlags,
            false
        );
        pass1Params.queueLimits[2] = usePersistentDag ? 1u : 0u;

        if (usePersistentDag)
        {
            struct ClearPersistentDagQueuesData
            {
                RDGUAVHandle queueA{};
                RDGUAVHandle occludedNodes{};
            };

            static_cast<void>(builder.addPass<ClearPersistentDagQueuesData>(
                "ClearPersistentDagQueues",
                RDGPassFlags::Compute,
                [&culling](RDGPassBuilder& passBuilder, ClearPersistentDagQueuesData& passData) -> void
            {
                static_cast<void>(passBuilder.writeBuffer(culling.dagQueueA, ResourceAccess::UAVCompute));
                static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedNodes, ResourceAccess::UAVCompute));
                passData.queueA = passBuilder.createUAV(
                    culling.dagQueueA, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
                );
                passData.occludedNodes = passBuilder.createUAV(
                    culling.pass1OccludedNodes, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
                );
            },
                [](const RDGPassExecutionContext& ctx, const ClearPersistentDagQueuesData& passData) -> void
            {
                const gp::rhi::resource::UIntVector4 zero{ 0u, 0u, 0u, 0u };
                ctx.cmdList.clearUAVUint(ctx.resources.getUAV(passData.queueA), zero);
                ctx.cmdList.clearUAVUint(ctx.resources.getUAV(passData.occludedNodes), zero);
            }
            ));
        }

        static_cast<void>(builder.addPass<ClusterDagSeedPassData>(
            "ClusterDagSeed",
            RDGPassFlags::Compute,
            [&renderer, &passResources, &settings, &culling, shadedView, pass1Params](
                RDGPassBuilder& passBuilder, ClusterDagSeedPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.readBuffer(culling.dagInstances, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.dagQueueA, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.dagQueueArgsA, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.dagQueueArgsB, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedNodeArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));

            passData.resources = passResources;
            passData.view = shadedView;
            passData.params = pass1Params;
            passData.pipeline = renderer.m_clusterDagSeedPipeline;
            passData.computeShader = settings.shaders.clusterDagSeedCS;
            passData.dagInstances = passBuilder.createSRV(
                culling.dagInstances,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(ClusterDagInstanceRecord)), culling.dagInstanceCount
                )
            );
            passData.outQueue = passBuilder.createUAV(
                culling.dagQueueA, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
            );
            passData.outQueueArgs = passBuilder.createUAV(
                culling.dagQueueArgsA, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
            passData.nextQueueArgs = passBuilder.createUAV(
                culling.dagQueueArgsB, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
            passData.clusterIndirectCounts = passBuilder.createUAV(
                culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterCullCountSlotCount)
            );
            passData.pass1OccludedNodeArgs = passBuilder.createUAV(
                culling.pass1OccludedNodeArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
            passData.dagStats = passBuilder.createUAV(
                culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount)
            );
            passData.swIndirectArgs = passBuilder.createUAV(
                culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
            );
            passData.dagInstanceCount = culling.dagInstanceCount;
        },
            [](const RDGPassExecutionContext& ctx, const ClusterDagSeedPassData& passData) -> void
        {
            if (passData.view == nullptr || passData.dagInstanceCount == 0u || !passData.pipeline.isValid() ||
                passData.resources.pipelines == nullptr || passData.resources.shaders == nullptr)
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
            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
            sp.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.dagInstances));
            sp.setUAVParameter(2u, ctx.resources.getUAV(passData.outQueue));
            sp.setUAVParameter(3u, ctx.resources.getUAV(passData.outQueueArgs));
            sp.setUAVParameter(4u, ctx.resources.getUAV(passData.nextQueueArgs));
            sp.setUAVParameter(5u, ctx.resources.getUAV(passData.clusterIndirectCounts));
            sp.setUAVParameter(6u, ctx.resources.getUAV(passData.pass1OccludedNodeArgs));
            sp.setUAVParameter(7u, ctx.resources.getUAV(passData.dagStats));
            sp.setUAVParameter(8u, ctx.resources.getUAV(passData.swIndirectArgs));
            ctx.cmdList.setBatchedShaderParameters(shader, sp);
            ctx.cmdList.dispatchComputeShader(
                getGroupCount(passData.dagInstanceCount, kClusterDagTraverseGroupSize), 1u, 1u
            );
        }
        ));

        if (usePersistentDag)
        {
            addClusterDagPersistentPass(
                builder,
                renderer.m_clusterDagPersistentPipeline,
                settings.shaders.clusterDagPersistentCS,
                renderer.m_clampPointSampler.get(),
                passResources,
                shadedView,
                culling,
                hzbHistoryPrev,
                pass1Params,
                false
            );
        }
        else
        {
            addClusterDagBfsPasses(
                builder,
                renderer.m_clusterDagClearQueuePipeline,
                renderer.m_clusterDagTraversePipeline,
                settings.shaders.clusterDagClearQueueCS,
                settings.shaders.clusterDagTraverseCS,
                renderer.m_clampPointSampler.get(),
                passResources,
                shadedView,
                culling,
                hzbHistoryPrev,
                pass1Params,
                false
            );
        }
        return;
    }

    // Wave 2b (Fallback): ClusterCull (Pass 1, Async), expanding visible instances from `InstanceCull` into compacted
    // visible clusters via frustum, normal-cone backface, subpixel, and previous-frame Hi-Z tests.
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
            const gp::Float32(&cullVP)[16] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                 ? renderer.m_frozenCullViewProj
                                                 : shadedView->viewProjection;
            const gp::Float32* const cullCamPos = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                      ? renderer.m_frozenCullCameraPos
                                                      : shadedView->cameraPosition;
            gp::memory::copyMemory(passData.unjitteredViewProj, cullVP, sizeof(passData.unjitteredViewProj));
            gp::memory::copyMemory(passData.cameraPosition, cullCamPos, sizeof(passData.cameraPosition));
        }
        gp::memory::copyMemory(passData.hzbViewProj, prevUnjitteredVP, sizeof(passData.hzbViewProj));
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
            if (settings.enableClusterFrustumCull)
            {
                flags |= ClusterCullFlags::Frustum;
            }
            if (settings.enableClusterConeCull)
            {
                flags |= ClusterCullFlags::NormalCone;
            }
            if (settings.enableClusterSubpixelCull)
            {
                flags |= ClusterCullFlags::Subpixel;
            }
            if (settings.enableHZBOcclusion && !settings.freezeCulling && hasValidHzbHistory &&
                (shadedView != nullptr) && shadedView->hasPrevViewProjection)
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
        gp::memory::copyMemory(globals.viewProj, passData.unjitteredViewProj, sizeof(globals.viewProj));
        gp::memory::copyMemory(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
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
            gp::memory::copyMemory(
                passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj)
            );
            gp::memory::copyMemory(passData.hzbViewProj, shadedView->viewProjection, sizeof(passData.hzbViewProj));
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
        gp::memory::copyMemory(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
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

    if (culling.useClusterDag && shadedView != nullptr)
    {
        const gp::Float32(&cullVP)[16] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                             ? renderer.m_frozenCullViewProj
                                             : shadedView->viewProjection;
        const gp::Float32(&cullCamPos)[3] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                ? renderer.m_frozenCullCameraPos
                                                : shadedView->cameraPosition;
        const gp::Float32 cullTanHalfFov = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                               ? renderer.m_frozenTanHalfFov
                                               : shadedView->tanHalfFov;
        ClusterCullFlags dagCullFlags = ClusterCullFlags::None;
        if (settings.enableGPUCulling)
        {
            if (settings.enableClusterFrustumCull)
            {
                dagCullFlags |= ClusterCullFlags::Frustum;
            }
            if (settings.enableClusterConeCull)
            {
                dagCullFlags |= ClusterCullFlags::NormalCone;
            }
            if (settings.enableClusterSubpixelCull)
            {
                dagCullFlags |= ClusterCullFlags::Subpixel;
            }
            if (settings.enableHZBOcclusion && !settings.freezeCulling)
            {
                dagCullFlags |= ClusterCullFlags::HZB;
            }
        }
        if (viewData.useSwRaster)
        {
            dagCullFlags |= ClusterCullFlags::SplitSwRaster;
        }
        if (culling.usePageStreaming)
        {
            dagCullFlags |= ClusterCullFlags::PageStreaming;
        }

        const bool usePersistentDag = settings.usePersistentDagTraversal &&
                                      renderer.m_clusterDagPersistentPipeline.isValid() &&
                                      settings.shaders.clusterDagPersistentCS.isValid();
        ClusterDagTraverseParams pass2Params = buildClusterDagTraverseParams(
            cullVP,
            cullVP,
            cullCamPos,
            cullTanHalfFov,
            viewData.width,
            viewData.height,
            hzbWidth,
            hzbHeight,
            hzbMipCount,
            settings.clusterDagMaxPixelsPerEdge,
            culling.maxDagQueueItems,
            culling.dagInstanceCount,
            culling.maxVisibleClusters,
            dagCullFlags,
            true
        );
        pass2Params.queueLimits[2] = usePersistentDag ? 1u : 0u;

        if (usePersistentDag)
        {
            addClusterDagPersistentPass(
                builder,
                renderer.m_clusterDagPersistentPipeline,
                settings.shaders.clusterDagPersistentCS,
                renderer.m_clampPointSampler.get(),
                passResources,
                shadedView,
                culling,
                hzbPass1,
                pass2Params,
                true
            );
        }
        else
        {
            addClusterDagBfsPasses(
                builder,
                renderer.m_clusterDagClearQueuePipeline,
                renderer.m_clusterDagTraversePipeline,
                settings.shaders.clusterDagClearQueueCS,
                settings.shaders.clusterDagTraverseCS,
                renderer.m_clampPointSampler.get(),
                passResources,
                shadedView,
                culling,
                hzbPass1,
                pass2Params,
                true
            );
        }

        // Non-blocking ring-buffered GPU stats readback (read back `kDagStatsReadbackSlots` frames later).
        const gp::UInt32 readbackSlot = renderer.m_dagStatsFrameCursor % DeferredRenderer::kDagStatsReadbackSlots;
        ++renderer.m_dagStatsFrameCursor;
        if (!renderer.m_dagStatsReadback[readbackSlot].isValid())
        {
            renderer.m_dagStatsReadback[readbackSlot] = gp::rhi::command::getImmediateCommandList().createBuffer(
                gp::rhi::resource::BufferCreateDesc::create(
                    "ClusterDagStatsReadback",
                    static_cast<gp::UInt32>(sizeof(ClusterDagStatsReadbackPayload)),
                    static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                    gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::StructuredBuffer
                )
            );
        }
        if (renderer.m_dagStatsReadback[readbackSlot].isValid())
        {
            const RDGBufferHandle readbackDst = builder.importExternalBuffer(
                "ClusterDagStatsReadback",
                renderer.m_dagStatsReadback[readbackSlot].get(),
                ResourceAccess::Discard,
                ResourceAccess::CopyDest
            );
            renderer.m_dagStatsReadbackWritten[readbackSlot] = true;

            static_cast<void>(builder.addPass<ClusterDagStatsReadbackPassData>(
                "ClusterDagStatsReadback",
                RDGPassFlags::Copy | RDGPassFlags::NeverCull,
                [readbackDst, &culling](RDGPassBuilder& passBuilder, ClusterDagStatsReadbackPassData& passData) -> void
            {
                static_cast<void>(passBuilder.readBuffer(culling.clusterStats, ResourceAccess::CopySrc));
                static_cast<void>(passBuilder.readBuffer(culling.clusterIndirectCounts, ResourceAccess::CopySrc));
                static_cast<void>(passBuilder.readBuffer(culling.swIndirectArgs, ResourceAccess::CopySrc));
                static_cast<void>(passBuilder.writeBuffer(readbackDst, ResourceAccess::CopyDest));
                passData.dstReadback = readbackDst;
                passData.clusterStats = culling.clusterStats;
                passData.clusterIndirectCounts = culling.clusterIndirectCounts;
                passData.swIndirectArgs = culling.swIndirectArgs;
            },
                [](const RDGPassExecutionContext& ctx, const ClusterDagStatsReadbackPassData& passData) -> void
            {
                gp::rhi::resource::Buffer* const dst = ctx.resources.getBuffer(passData.dstReadback);
                gp::rhi::resource::Buffer* const stats = ctx.resources.getBuffer(passData.clusterStats);
                gp::rhi::resource::Buffer* const counts = ctx.resources.getBuffer(passData.clusterIndirectCounts);
                gp::rhi::resource::Buffer* const swArgs = ctx.resources.getBuffer(passData.swIndirectArgs);
                if (dst == nullptr || stats == nullptr || counts == nullptr || swArgs == nullptr)
                {
                    return;
                }
                ctx.cmdList.copyBufferRegion(dst, 0u, stats, 0u, sizeof(ClusterDagTraverseStats));
                ctx.cmdList.copyBufferRegion(dst, sizeof(ClusterDagTraverseStats), counts, 0u, sizeof(gp::UInt32));
                ctx.cmdList.copyBufferRegion(
                    dst, sizeof(ClusterDagTraverseStats) + sizeof(gp::UInt32), swArgs, 0u, sizeof(gp::UInt32)
                );
            }
            ));
        }
        return;
    }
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
            const gp::Float32(&cullVP)[16] = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                 ? renderer.m_frozenCullViewProj
                                                 : shadedView->viewProjection;
            const gp::Float32* const cullCamPos = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
                                                      ? renderer.m_frozenCullCameraPos
                                                      : shadedView->cameraPosition;
            gp::memory::copyMemory(passData.unjitteredViewProj, cullVP, sizeof(passData.unjitteredViewProj));
            gp::memory::copyMemory(passData.hzbViewProj, cullVP, sizeof(passData.hzbViewProj));
            gp::memory::copyMemory(passData.cameraPosition, cullCamPos, sizeof(passData.cameraPosition));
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
            if (settings.enableClusterFrustumCull)
            {
                flags |= ClusterCullFlags::Frustum;
            }
            if (settings.enableClusterConeCull)
            {
                flags |= ClusterCullFlags::NormalCone;
            }
            if (settings.enableClusterSubpixelCull)
            {
                flags |= ClusterCullFlags::Subpixel;
            }
            if (settings.enableHZBOcclusion && !settings.freezeCulling && (shadedView != nullptr))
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
        gp::memory::copyMemory(globals.viewProj, passData.unjitteredViewProj, sizeof(globals.viewProj));
        gp::memory::copyMemory(globals.hzbViewProj, passData.hzbViewProj, sizeof(globals.hzbViewProj));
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

void DeferredRenderer::addClusterDagShadowViewPass(
    gp::rdg::RDGBuilder& builder,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const gp::UInt32 cascadeIndex,
    const gp::Float32 (&cascadeViewProj)[16],
    RDGBufferHandle& outVisibleClusters,
    RDGBufferHandle& outIndirectArgs,
    RDGBufferHandle& outIndirectCounts
) noexcept
{
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    if (shadedView == nullptr || !culling.useClusterDag)
    {
        return;
    }

    constexpr gp::UInt32 kQueueItemStride = static_cast<gp::UInt32>(sizeof(ClusterDagQueueItem));
    constexpr gp::UInt32 kClusterIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
    constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    const gp::UInt32 maxClusters = culling.maxVisibleClusters;
    const gp::UInt32 maxQueue = culling.maxDagQueueItems;

    // Allocate per-cascade transient buffers so all 4 shadow cascades can execute cleanly without clobbering the main
    // view's Pass 1 / Pass 2 `visibleClusters` or `pass1OccludedNodes`.
    CullingData shadowCulling = culling;
    shadowCulling.visibleClusters = builder.createBuffer(
        "ShadowDagVisibleClusters",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagVisibleClusters",
            maxClusters * static_cast<gp::UInt32>(sizeof(VisibleCluster)),
            static_cast<gp::UInt32>(sizeof(VisibleCluster)),
            kStructuredRW
        )
    );
    shadowCulling.clusterIndirectArgs = builder.createBuffer(
        "ShadowDagIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagIndirectArgs", maxClusters * kClusterIndirectStride, kClusterIndirectStride, kIndirectRW
        )
    );
    shadowCulling.disoccludedClusterArgs = shadowCulling.clusterIndirectArgs;
    shadowCulling.clusterIndirectCounts = builder.createBuffer(
        "ShadowDagIndirectCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagIndirectCounts", kClusterCullCountSlotCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    shadowCulling.clusterStats = builder.createBuffer(
        "ShadowDagStats",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagStats", kClusterDagStatsCounterCount * kUintStride, kUintStride, kStructuredRW
        )
    );
    shadowCulling.swClusterIndices = builder.createBuffer(
        "ShadowDagSwIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagSwIndices", maxClusters * kUintStride, kUintStride, kStructuredRW
        )
    );
    shadowCulling.disoccludedSwClusterIndices = shadowCulling.swClusterIndices;
    shadowCulling.swIndirectArgs = builder.createBuffer(
        "ShadowDagSwIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagSwIndirectArgs", kSwClusterIndirectArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    shadowCulling.dagQueueA = builder.createBuffer(
        "ShadowDagQueueA",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagQueueA", maxQueue * kQueueItemStride, kQueueItemStride, kStructuredRW
        )
    );
    shadowCulling.dagQueueB = builder.createBuffer(
        "ShadowDagQueueB",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagQueueB", maxQueue * kQueueItemStride, kQueueItemStride, kStructuredRW
        )
    );
    shadowCulling.dagQueueArgsA = builder.createBuffer(
        "ShadowDagQueueArgsA",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagQueueArgsA", kClusterDagQueueArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    shadowCulling.dagQueueArgsB = builder.createBuffer(
        "ShadowDagQueueArgsB",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagQueueArgsB", kClusterDagQueueArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    shadowCulling.pass1OccludedNodes = builder.createBuffer(
        "ShadowDagUnusedOccNodes",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagUnusedOccNodes", maxQueue * kQueueItemStride, kQueueItemStride, kStructuredRW
        )
    );
    shadowCulling.pass1OccludedNodeArgs = builder.createBuffer(
        "ShadowDagUnusedOccArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagUnusedOccArgs", kClusterDagQueueArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );

    const RDGTextureHandle dummyHzb = builder.createTexture(
        "ShadowDagDummyHZB", makeTargetDesc("ShadowDagDummyHZB", 1u, 1u, gp::rhi::PixelFormat::R32_Float, kStorage)
    );

    // VSM-style shadow LOD scaling: select clusters relative to the main camera with relaxed pixel error on distant
    // cascades, frustum-culled tightly against `cascadeViewProj` (no HZB, no SW split).
    ClusterCullFlags shadowFlags = ClusterCullFlags::None;
    if (settings.enableGPUCulling && settings.enableClusterFrustumCull)
    {
        shadowFlags |= ClusterCullFlags::Frustum;
    }
    const gp::Float32 shadowErrorScale = 1.0f + static_cast<gp::Float32>(cascadeIndex) * 0.75f;
    const bool usePersistentDag = settings.usePersistentDagTraversal && m_clusterDagPersistentPipeline.isValid() &&
                                  settings.shaders.clusterDagPersistentCS.isValid();
    ClusterDagTraverseParams shadowParams = buildClusterDagTraverseParams(
        cascadeViewProj,
        cascadeViewProj,
        shadedView->cameraPosition,
        shadedView->tanHalfFov,
        viewData.shadowMapSize,
        viewData.shadowMapSize,
        1u,
        1u,
        1u,
        settings.clusterDagMaxPixelsPerEdge * shadowErrorScale,
        maxQueue,
        culling.dagInstanceCount,
        maxClusters,
        shadowFlags,
        false
    );
    shadowParams.queueLimits[2] = usePersistentDag ? 1u : 0u;

    if (usePersistentDag)
    {
        struct ClearShadowDagQueueData
        {
            RDGUAVHandle queueA{};
        };

        static_cast<void>(builder.addPass<ClearShadowDagQueueData>(
            "ClearShadowPersistentDagQueue",
            RDGPassFlags::Compute,
            [shadowCulling](RDGPassBuilder& passBuilder, ClearShadowDagQueueData& passData) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(shadowCulling.dagQueueA, ResourceAccess::UAVCompute));
            passData.queueA = passBuilder.createUAV(
                shadowCulling.dagQueueA, makeStructuredBufferUAVDesc(kQueueItemStride, shadowCulling.maxDagQueueItems)
            );
        },
            [](const RDGPassExecutionContext& ctx, const ClearShadowDagQueueData& passData) -> void
        {
            ctx.cmdList.clearUAVUint(
                ctx.resources.getUAV(passData.queueA), gp::rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u }
            );
        }
        ));
    }

    static_cast<void>(builder.addPass<ClusterDagSeedPassData>(
        "ShadowClusterDagSeed",
        RDGPassFlags::Compute,
        [this, &passResources, &settings, shadowCulling, shadedView, shadowParams](
            RDGPassBuilder& passBuilder, ClusterDagSeedPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readBuffer(shadowCulling.dagInstances, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.dagQueueA, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.dagQueueArgsA, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.dagQueueArgsB, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.clusterIndirectCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.pass1OccludedNodeArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.clusterStats, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(shadowCulling.swIndirectArgs, ResourceAccess::UAVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        passData.params = shadowParams;
        passData.pipeline = m_clusterDagSeedPipeline;
        passData.computeShader = settings.shaders.clusterDagSeedCS;
        passData.dagInstances = passBuilder.createSRV(
            shadowCulling.dagInstances,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(ClusterDagInstanceRecord)), shadowCulling.dagInstanceCount
            )
        );
        passData.outQueue = passBuilder.createUAV(
            shadowCulling.dagQueueA, makeStructuredBufferUAVDesc(kQueueItemStride, shadowCulling.maxDagQueueItems)
        );
        passData.outQueueArgs = passBuilder.createUAV(
            shadowCulling.dagQueueArgsA, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.nextQueueArgs = passBuilder.createUAV(
            shadowCulling.dagQueueArgsB, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.clusterIndirectCounts = passBuilder.createUAV(
            shadowCulling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterCullCountSlotCount)
        );
        passData.pass1OccludedNodeArgs = passBuilder.createUAV(
            shadowCulling.pass1OccludedNodeArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.dagStats = passBuilder.createUAV(
            shadowCulling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount)
        );
        passData.swIndirectArgs = passBuilder.createUAV(
            shadowCulling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
        );
        passData.dagInstanceCount = shadowCulling.dagInstanceCount;
    },
        [](const RDGPassExecutionContext& ctx, const ClusterDagSeedPassData& passData) -> void
    {
        if (passData.view == nullptr || passData.dagInstanceCount == 0u || !passData.pipeline.isValid() ||
            passData.resources.pipelines == nullptr || passData.resources.shaders == nullptr)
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
        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
        sp.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.dagInstances));
        sp.setUAVParameter(2u, ctx.resources.getUAV(passData.outQueue));
        sp.setUAVParameter(3u, ctx.resources.getUAV(passData.outQueueArgs));
        sp.setUAVParameter(4u, ctx.resources.getUAV(passData.nextQueueArgs));
        sp.setUAVParameter(5u, ctx.resources.getUAV(passData.clusterIndirectCounts));
        sp.setUAVParameter(6u, ctx.resources.getUAV(passData.pass1OccludedNodeArgs));
        sp.setUAVParameter(7u, ctx.resources.getUAV(passData.dagStats));
        sp.setUAVParameter(8u, ctx.resources.getUAV(passData.swIndirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, sp);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.dagInstanceCount, kClusterDagTraverseGroupSize), 1u, 1u
        );
    }
    ));

    if (usePersistentDag)
    {
        addClusterDagPersistentPass(
            builder,
            m_clusterDagPersistentPipeline,
            settings.shaders.clusterDagPersistentCS,
            m_clampPointSampler.get(),
            passResources,
            shadedView,
            shadowCulling,
            dummyHzb,
            shadowParams,
            false
        );
    }
    else
    {
        addClusterDagBfsPasses(
            builder,
            m_clusterDagClearQueuePipeline,
            m_clusterDagTraversePipeline,
            settings.shaders.clusterDagClearQueueCS,
            settings.shaders.clusterDagTraverseCS,
            m_clampPointSampler.get(),
            passResources,
            shadedView,
            shadowCulling,
            dummyHzb,
            shadowParams,
            false
        );
    }

    outVisibleClusters = shadowCulling.visibleClusters;
    outIndirectArgs = shadowCulling.clusterIndirectArgs;
    outIndirectCounts = shadowCulling.clusterIndirectCounts;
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
