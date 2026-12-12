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
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "commands/CommandTypes.hpp"
#include "core/ResourceEnums.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "geometry/ClusterDag.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Frustum.hpp"
#include "memory/Memory.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/Texture.hpp"
#include "scene/RenderScene.hpp"          // IWYU pragma: keep
#include "shaders/ComputeShader.hpp"      // IWYU pragma: keep
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/ShaderParameters.hpp"   // IWYU pragma: keep
#include "transfer/RDGCopyPasses.hpp"
#include "virtualgeometry/ClusterDagTraversalPasses.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <cmath>   // IWYU pragma: keep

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

/// @brief Shader parameters of `SceneScatterUpload.hlsl`; the four targets follow `GpuSceneBuffer` order.
GP_BEGIN_SHADER_PARAMS(SceneScatterUploadParams)
GP_CONSTANTS(SceneScatterUploadGlobals, globals)
GP_SRV_BUFFER(gUploadRecords)
GP_UAV_BUFFER(gInstanceBounds)
GP_UAV_BUFFER(gWorldFromLocal)
GP_UAV_BUFFER(gPrevWorldFromLocal)
GP_UAV_BUFFER(gInstanceData)
GP_END_SHADER_PARAMS()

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

/// @brief Shader parameters of `ClusterCull.hlsl` (Pass 1 and Pass 2).
GP_BEGIN_SHADER_PARAMS(ClusterCullShaderParams)
GP_CONSTANTS(ClusterCullParams, globals)
GP_TEXTURE(gHZB)
GP_SAMPLER(gPointClampSampler)
GP_SRV_BUFFER(gVisibleInstanceArgs)
GP_SRV_BUFFER(gInstanceCounts)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gMeshlets)
GP_SRV_BUFFER(gMeshletBounds)
GP_UAV_BUFFER(gVisibleClusters)
GP_UAV_BUFFER(gClusterIndirectArgs)
GP_UAV_BUFFER(gDisoccludedClusterArgs)
GP_UAV_BUFFER(gClusterIndirectCounts)
GP_UAV_BUFFER(gPass1OccludedClusters)
GP_UAV_BUFFER(gPass1OccludedClusterCount)
GP_UAV_BUFFER(gClusterStats)
GP_UAV_BUFFER(gSwClusterIndices)
GP_UAV_BUFFER(gSwIndirectArgs)
GP_END_SHADER_PARAMS()

/// @brief Packed GPU readback layout matching `ClusterDagStatsReadback` (traverse counters, then HW and SW counts).
struct ClusterDagStatsReadbackPayload
{
    ClusterDagTraverseStats traverse{};
    gp::UInt32 hwClusters{ 0u };
    gp::UInt32 swClusters{ 0u };
};

static_assert(sizeof(ClusterDagStatsReadbackPayload) == sizeof(ClusterDagTraverseStats) + 2u * sizeof(gp::UInt32));

/// @brief Shader parameters of `BuildHZB.hlsl`: one UAV per Hi-Z mip slot, then the single-pass counter.
GP_BEGIN_SHADER_PARAMS(BuildHzbShaderParams)
GP_CONSTANTS(BuildHzbParams, globals)
GP_TEXTURE(gSceneDepth)
GP_UAV_TEXTURE(gHZBMip0)
GP_UAV_TEXTURE(gHZBMip1)
GP_UAV_TEXTURE(gHZBMip2)
GP_UAV_TEXTURE(gHZBMip3)
GP_UAV_TEXTURE(gHZBMip4)
GP_UAV_TEXTURE(gHZBMip5)
GP_UAV_TEXTURE(gHZBMip6)
GP_UAV_TEXTURE(gHZBMip7)
GP_UAV_TEXTURE(gHZBMip8)
GP_UAV_TEXTURE(gHZBMip9)
GP_UAV_TEXTURE(gHZBMip10)
GP_UAV_TEXTURE(gHZBMip11)
GP_UAV_TEXTURE(gHZBMip12)
GP_UAV_BUFFER(gSpdCounter)
GP_END_SHADER_PARAMS()

static_assert(DeferredRenderer::kMaxHzbMipCount == 13u, "BuildHzbShaderParams declares one gHZBMip member per slot.");

/// @brief Writes the six inward-facing frustum planes of a Reverse-Z view-projection into a GPU `float4[6]` array.
/// @details Plane order is `FrustumPlane` (Left, Right, Bottom, Top, Near, Far), each `(normal, distance)`. The
///          extraction itself is `Frustum::fromViewProjection`, which takes the row-vector SIMD form: the transpose.
/// @param[in] viewProjection Column-vector view-projection.
/// @param[out] outPlanes Receives the planes.
void extractFrustumPlanes(const math::Matrix4x4F& viewProjection, gp::Float32 (&outPlanes)[6][4]) noexcept
{
    const math::Frustum frustum = math::Frustum::fromViewProjection(viewProjection.transposed().toSimd());
    for (gp::UInt32 p = 0u; p < math::Frustum::kPlaneCount; ++p)
    {
        const math::Plane& plane = frustum.planes[p];
        outPlanes[p][0] = plane.normal.x;
        outPlanes[p][1] = plane.normal.y;
        outPlanes[p][2] = plane.normal.z;
        outPlanes[p][3] = plane.distance;
    }
}

/// @brief Creates the views of `InstanceCull.hlsl` that both culling passes share.
/// @param[in,out] builder Graph builder.
/// @param[in] culling Frame culling resources.
/// @param[out] outParams Receives every resource member; the scene SRVs stay null without a GPU Scene.
/// @return Instances to cull: `culling.instanceCount`, or 0 when the GPU Scene buffers are missing.
[[nodiscard]] gp::UInt32 makeInstanceCullViews(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, InstanceCullParams& outParams
) noexcept
{
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    constexpr gp::UInt32 kUIntStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    const gp::UInt32 indirectArgCount = (1u + DeferredRenderer::kShadowCascadeCount) * culling.indirectViewStride;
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

/// @brief Fills the `$Globals` fields both `InstanceCull` passes set.
/// @param[in] hzbViewProj View-projection the Hi-Z was built with.
/// @param[in] drawCount Instances to cull.
/// @param[in] enableFrustum Frustum test switch.
/// @param[in] enableHZB Hi-Z occlusion test switch.
/// @param[in] hzbWidth Hi-Z mip-0 width.
/// @param[in] hzbHeight Hi-Z mip-0 height.
/// @param[in] hzbMipCount Hi-Z mip count.
/// @param[in] indirectViewStride Draw slots per culled view.
/// @param[in] isPass2 True for the disocclusion pass.
/// @param[out] outGlobals Receives the fields.
void fillInstanceCullGlobals(
    const math::Matrix4x4F& hzbViewProj,
    const gp::UInt32 drawCount,
    const bool enableFrustum,
    const bool enableHZB,
    const gp::UInt32 hzbWidth,
    const gp::UInt32 hzbHeight,
    const gp::UInt32 hzbMipCount,
    const gp::UInt32 indirectViewStride,
    const bool isPass2,
    InstanceCullGlobals& outGlobals
) noexcept
{
    rendercore::toGpuColumnMajor(hzbViewProj, outGlobals.hzbViewProj);
    outGlobals.cullParams[0] = static_cast<gp::Float32>(drawCount);
    outGlobals.cullParams[1] = enableFrustum ? 1.0f : 0.0f;
    outGlobals.cullParams[2] = enableHZB ? 1.0f : 0.0f;
    outGlobals.cullParams[3] = static_cast<gp::Float32>((hzbMipCount > 0u) ? (hzbMipCount - 1u) : 0u);
    outGlobals.hzbSize[0] = static_cast<gp::Float32>(hzbWidth);
    outGlobals.hzbSize[1] = static_cast<gp::Float32>(hzbHeight);
    outGlobals.hzbSize[2] = static_cast<gp::Float32>(indirectViewStride);
    outGlobals.hzbSize[3] = isPass2 ? 1.0f : 0.0f;
}

/// @brief Creates the views of `ClusterCull.hlsl` that both cluster culling passes share.
/// @param[in,out] builder Graph builder.
/// @param[in] culling Frame culling resources.
/// @param[in] shadedView Frame view (its geometry pool sizes the meshlet views), or `nullptr`.
/// @param[out] outParams Receives every buffer member except `gVisibleInstanceArgs`; the scene and meshlet SRVs stay
///             null when any of their buffers is missing.
/// @return Instances to expand: `culling.instanceCount`, or 0 when a scene or meshlet buffer is missing.
[[nodiscard]] gp::UInt32 makeClusterCullViews(
    gp::rdg::RDGBuilder& builder,
    const CullingData& culling,
    const ShadedView* const shadedView,
    ClusterCullShaderParams& outParams
) noexcept
{
    constexpr gp::UInt32 kClusterIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
    constexpr gp::UInt32 kUIntStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    const gp::UInt32 maxVisibleClusters = culling.maxVisibleClusters;
    outParams.gInstanceCounts = builder.createSRV(
        culling.indirectDrawCounts, makeStructuredBufferSRVDesc(kUIntStride, kIndirectCountSlotCount)
    );
    outParams.gVisibleClusters = builder.createUAV(
        culling.visibleClusters,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), maxVisibleClusters)
    );
    outParams.gClusterIndirectArgs = builder.createUAV(
        culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, maxVisibleClusters)
    );
    outParams.gDisoccludedClusterArgs = builder.createUAV(
        culling.disoccludedClusterArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, maxVisibleClusters)
    );
    outParams.gClusterIndirectCounts = builder.createUAV(
        culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUIntStride, kClusterCullCountSlotCount)
    );
    outParams.gPass1OccludedClusters = builder.createUAV(
        culling.pass1OccludedClusters,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)), maxVisibleClusters)
    );
    outParams.gPass1OccludedClusterCount =
        builder.createUAV(culling.pass1OccludedClusterCount, makeStructuredBufferUAVDesc(kUIntStride, 1u));
    outParams.gClusterStats = builder.createUAV(
        culling.clusterStats, makeStructuredBufferUAVDesc(kUIntStride, kClusterCullStatsCounterCount)
    );
    outParams.gSwClusterIndices =
        builder.createUAV(culling.swClusterIndices, makeStructuredBufferUAVDesc(kUIntStride, maxVisibleClusters));
    outParams.gSwIndirectArgs = builder.createUAV(
        culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUIntStride, kSwClusterIndirectArgsUintCount)
    );

    const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
    const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
    if (shadedView == nullptr || !instanceData.isValid() || !worldFromLocal.isValid() || !culling.meshlets.isValid() ||
        !culling.meshletBounds.isValid())
    {
        return 0u;
    }
    outParams.gInstanceData = builder.createSRV(
        instanceData,
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
    );
    outParams.gWorldFromLocal = builder.createSRV(
        worldFromLocal,
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
    );
    const GeometryPool& pool = shadedView->resources->getGeometryPool();
    const gp::UInt32 meshletCapacity = static_cast<gp::UInt32>(
        pool.getBuffer(GeometryArena::Meshlet)->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet)
    );
    outParams.gMeshlets = builder.createSRV(
        culling.meshlets,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), meshletCapacity)
    );
    outParams.gMeshletBounds = builder.createSRV(
        culling.meshletBounds,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::MeshletBounds), meshletCapacity)
    );
    return culling.instanceCount;
}

/// @brief Fills the `$Globals` of `ClusterCull.hlsl`.
/// @param[in] viewProj Unjittered culling view-projection.
/// @param[in] hzbViewProj View-projection the bound Hi-Z was built with.
/// @param[in] cameraPosition Culling camera position.
/// @param[in] viewportWidth Viewport width in pixels.
/// @param[in] viewportHeight Viewport height in pixels.
/// @param[in] hzbWidth Hi-Z mip-0 width.
/// @param[in] hzbHeight Hi-Z mip-0 height.
/// @param[in] hzbMipCount Hi-Z mip count.
/// @param[in] flags Enabled cluster tests.
/// @param[in] maxVisibleClusters Capacity of the visible-cluster list.
/// @param[in] isPass2 True for the disocclusion pass.
/// @return The constants block.
[[nodiscard]] ClusterCullParams makeClusterCullGlobals(
    const math::Matrix4x4F& viewProj,
    const math::Matrix4x4F& hzbViewProj,
    const gp::Float32 (&cameraPosition)[3],
    const gp::UInt32 viewportWidth,
    const gp::UInt32 viewportHeight,
    const gp::UInt32 hzbWidth,
    const gp::UInt32 hzbHeight,
    const gp::UInt32 hzbMipCount,
    const ClusterCullFlags flags,
    const gp::UInt32 maxVisibleClusters,
    const bool isPass2
) noexcept
{
    ClusterCullParams globals{};
    rendercore::toGpuColumnMajor(viewProj, globals.viewProj);
    rendercore::toGpuColumnMajor(hzbViewProj, globals.hzbViewProj);
    extractFrustumPlanes(viewProj, globals.frustumPlanes);
    globals.cameraPosition[0] = cameraPosition[0];
    globals.cameraPosition[1] = cameraPosition[1];
    globals.cameraPosition[2] = cameraPosition[2];
    globals.viewportSize[0] = static_cast<gp::Float32>(viewportWidth);
    globals.viewportSize[1] = static_cast<gp::Float32>(viewportHeight);
    globals.viewportSize[2] = static_cast<gp::Float32>(hzbWidth);
    globals.viewportSize[3] = static_cast<gp::Float32>(hzbHeight);
    globals.cullFlags[0] = static_cast<gp::UInt32>(flags);
    globals.cullFlags[1] = (hzbMipCount > 0u) ? (hzbMipCount - 1u) : 0u;
    globals.cullFlags[2] = maxVisibleClusters;
    globals.cullFlags[3] = isPass2 ? 1u : 0u;
    return globals;
}

/// @brief Builds `ClusterDagTraverseParams` for Pass 1 or Pass 2 DAG BFS traversal.
[[nodiscard]] ClusterDagTraverseParams buildClusterDagTraverseParams(
    const math::Matrix4x4F& cullVP,
    const math::Matrix4x4F& hzbVP,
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
    rendercore::toGpuColumnMajor(cullVP, params.viewProj);
    rendercore::toGpuColumnMajor(hzbVP, params.hzbViewProj);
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
    const math::Matrix4x4F& prevUnjitteredVP = viewData.prevUnjitteredViewProj;
    const math::Matrix4x4F(&cascadeVP)[kShadowCascadeCount] = viewData.cascadeViewProj;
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

    // Cluster-DAG stats written `kReadLatencyFrames` frames ago: that frame has retired, so the read never waits.
    ClusterDagStatsReadbackPayload dagStats{};
    if (renderer.m_dagStatsReadback.tryRead(
            builder.getFrameIndex(),
            gp::VectorView<gp::UInt8>(reinterpret_cast<gp::UInt8*>(&dagStats), sizeof(dagStats))
        ))
    {
        renderer.m_clusterDagStats.traverse = dagStats.traverse;
        renderer.m_clusterDagStats.hwClusters = dagStats.hwClusters;
        renderer.m_clusterDagStats.swClusters = dagStats.swClusters;
        renderer.m_clusterDagStats.isActive = true;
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
                          gpuScene.hasAllClusterDags() && settings.shaders.clusterDagSeedCS.isValid() &&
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
            maxVisibleClusters * static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
            static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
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
                void* const mapped = ctx.cmdList.lockBuffer(
                    swArgsBuffer,
                    0u,
                    sizeof(kSwClusterIndirectArgsReset),
                    gp::rhi::resource::ResourceLockMode::WriteOnly
                );
                if (mapped != nullptr)
                {
                    gp::memory::copyMemory(mapped, kSwClusterIndirectArgsReset, sizeof(kSwClusterIndirectArgsReset));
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
                    rendercore::ClusterDagInstanceRecord* const dagRecords =
                        static_cast<rendercore::ClusterDagInstanceRecord*>(ctx.cmdList.lockBuffer(
                            dagBuffer,
                            0u,
                            passData.dagInstanceCount *
                                static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord)),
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
        SceneScatterUploadParams scatter{};
        scatter.globals.scatterParams[0] = recordCount;
        scatter.gUploadRecords = builder.createSRV(
            upload, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuSceneUploadRecord)), gpuSceneCapacity)
        );
        gp::rdg::RDGUAVHandle* const targets[] = {
            &scatter.gInstanceBounds, &scatter.gWorldFromLocal, &scatter.gPrevWorldFromLocal, &scatter.gInstanceData
        };
        static_assert(sizeof(targets) / sizeof(targets[0]) == static_cast<gp::UInt32>(GpuSceneBuffer::Count));
        for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
        {
            *targets[i] = builder.createUAV(
                culling.gpuScene[i],
                makeStructuredBufferUAVDesc(GpuScene::getStride(static_cast<GpuSceneBuffer>(i)), gpuSceneCapacity)
            );
        }
        const gp::rdg::RDGComputeShader scatterShader{ passResources.shaders,
                                                       passResources.pipelines,
                                                       settings.shaders.sceneScatterUploadCS,
                                                       renderer.m_sceneScatterUploadPipeline };
        const gp::rdg::RDGGroupCount scatterGroups{ (recordCount > 0u) ? getGroupCount(recordCount, 64u) : 0u, 1u, 1u };
        static_cast<void>(
            gp::rdg::addComputePass(builder, "SceneScatterUpload", scatter, scatterShader, scatterGroups)
        );
    }

    // Wave 2: InstanceCull (Pass 1, Async), feeding compacted indirect draw args + counts to shadow cascades and
    // Pass 1 depth pre-pass, and recording Pass-1-occluded draw indices for InstanceCullPass2.
    {
        InstanceCullParams cull{};
        const gp::UInt32 sceneInstanceCount = makeInstanceCullViews(builder, culling, cull);
        const gp::UInt32 drawCount = (shadedView != nullptr) ? sceneInstanceCount : 0u;
        math::Matrix4x4F cullVP{};
        if (shadedView != nullptr)
        {
            cullVP = (settings.freezeCulling && renderer.m_hasFrozenCullCamera) ? renderer.m_frozenCullViewProj
                                                                                : shadedView->viewProjection;
        }
        const bool enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && !settings.freezeCulling &&
                               hasValidHzbHistory && (shadedView != nullptr) && shadedView->hasPrevViewProjection;
        fillInstanceCullGlobals(
            prevUnjitteredVP,
            drawCount,
            settings.enableGPUCulling,
            enableHZB,
            hzbWidth,
            hzbHeight,
            hzbMipCount,
            indirectViewStride,
            false,
            cull.globals
        );
        rendercore::toGpuColumnMajor(cascadeVP, cull.globals.cascadeViewProj);
        extractFrustumPlanes(cullVP, cull.globals.frustumPlanes);
        cull.gHZB = hzbHistoryPrev;
        cull.gPointClampSampler = renderer.m_clampPointSampler.get();
        const gp::rdg::RDGComputeShader cullShader{ passResources.shaders,
                                                    passResources.pipelines,
                                                    settings.shaders.instanceCullCS,
                                                    renderer.m_instanceCullPipeline };
        const gp::rdg::RDGGroupCount cullGroups{ (drawCount > 0u) ? getGroupCount(drawCount, 64u) : 0u, 1u, 1u };
        static_cast<void>(
            gp::rdg::addComputePass(builder, "InstanceCull", cull, cullShader, cullGroups, RDGPassFlags::AsyncCompute)
        );
    }

    // `GeometryPool` buffers: written only by uploads outside the graph, which leave every arena in the pool's rest
    // state (vertex-stage SRV), so all of them import and leave in that state.
    if (hasGpuScene && shadedView != nullptr)
    {
        constexpr ResourceAccess kPoolRestAccess = ResourceAccess::SRVGraphicsNonPixel;
        const GeometryPool& pool = shadedView->resources->getGeometryPool();
        gp::rhi::resource::Buffer* const positions = pool.getBuffer(GeometryArena::Position);
        gp::rhi::resource::Buffer* const tangentFrames = pool.getBuffer(GeometryArena::TangentFrame);
        gp::rhi::resource::Buffer* const uv0 = pool.getBuffer(GeometryArena::UV0);
        if (positions != nullptr && tangentFrames != nullptr && uv0 != nullptr)
        {
            culling.positions =
                builder.importExternalBuffer("GeometryPool.Position", positions, kPoolRestAccess, kPoolRestAccess);
            culling.tangentFrames = builder.importExternalBuffer(
                "GeometryPool.TangentFrame", tangentFrames, kPoolRestAccess, kPoolRestAccess
            );
            culling.uv0 = builder.importExternalBuffer("GeometryPool.UV0", uv0, kPoolRestAccess, kPoolRestAccess);
        }

        gp::rhi::resource::Buffer* const meshlets = pool.getBuffer(GeometryArena::Meshlet);
        gp::rhi::resource::Buffer* const meshletBounds = pool.getBuffer(GeometryArena::MeshletBounds);
        gp::rhi::resource::Buffer* const meshletVertices = pool.getBuffer(GeometryArena::MeshletVertex);
        gp::rhi::resource::Buffer* const meshletTriangles = pool.getBuffer(GeometryArena::MeshletTriangle);
        if (meshlets != nullptr && meshletBounds != nullptr)
        {
            culling.meshlets =
                builder.importExternalBuffer("GeometryPool.Meshlet", meshlets, kPoolRestAccess, kPoolRestAccess);
            culling.meshletBounds = builder.importExternalBuffer(
                "GeometryPool.MeshletBounds", meshletBounds, kPoolRestAccess, kPoolRestAccess
            );
            culling.meshletCapacity =
                static_cast<gp::UInt32>(meshlets->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet));
        }
        if (meshletVertices != nullptr && meshletTriangles != nullptr)
        {
            culling.meshletVertices = builder.importExternalBuffer(
                "GeometryPool.MeshletVertex", meshletVertices, kPoolRestAccess, kPoolRestAccess
            );
            culling.meshletTriangles = builder.importExternalBuffer(
                "GeometryPool.MeshletTriangle", meshletTriangles, kPoolRestAccess, kPoolRestAccess
            );
        }
        gp::rhi::resource::Buffer* const clusterNodes = pool.getBuffer(GeometryArena::ClusterNode);
        gp::rhi::resource::Buffer* const clusterGroups = pool.getBuffer(GeometryArena::ClusterGroup);
        gp::rhi::resource::Buffer* const clusterSourceGroups = pool.getBuffer(GeometryArena::ClusterSourceGroup);
        gp::rhi::resource::Buffer* const clusterPageFixups = pool.getBuffer(GeometryArena::ClusterPageFixup);
        if (clusterNodes != nullptr && clusterGroups != nullptr && clusterSourceGroups != nullptr)
        {
            culling.clusterNodes = builder.importExternalBuffer(
                "GeometryPool.ClusterNode", clusterNodes, kPoolRestAccess, kPoolRestAccess
            );
            culling.clusterGroups = builder.importExternalBuffer(
                "GeometryPool.ClusterGroup", clusterGroups, kPoolRestAccess, kPoolRestAccess
            );
            culling.clusterSourceGroups = builder.importExternalBuffer(
                "GeometryPool.ClusterSourceGroup", clusterSourceGroups, kPoolRestAccess, kPoolRestAccess
            );
            if (clusterPageFixups != nullptr)
            {
                culling.clusterPageFixups = builder.importExternalBuffer(
                    "GeometryPool.ClusterPageFixup", clusterPageFixups, kPoolRestAccess, kPoolRestAccess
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
                    static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)),
                    static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry))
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
        createClusterDagQueueBuffers(builder, ClusterDagTraversalView::Main, maxVisibleClusters, culling);

        const math::Matrix4x4F& cullVP = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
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

        const ClusterDagTraverseParams pass1Params = buildClusterDagTraverseParams(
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
            culling.maxDagQueueItems,
            culling.dagInstanceCount,
            maxVisibleClusters,
            dagCullFlags,
            false
        );
        const ClusterDagTraversalShaders dagShaders = renderer.getClusterDagTraversalShaders(settings);
        addClusterDagSeedPass(builder, "ClusterDagSeed", dagShaders, passResources, shadedView, culling, pass1Params);
        addClusterDagTraversalPasses(
            builder,
            dagShaders,
            passResources,
            shadedView,
            culling,
            hzbHistoryPrev,
            pass1Params,
            ClusterDagNodeList::Instances
        );
        return;
    }

    // Wave 2b (Fallback): ClusterCull (Pass 1, Async), expanding visible instances from `InstanceCull` into compacted
    // visible clusters via frustum, normal-cone backface, subpixel, and previous-frame Hi-Z tests.
    ClusterCullShaderParams cull{};
    const gp::UInt32 cullInstanceCount = makeClusterCullViews(builder, culling, shadedView, cull);
    cull.gVisibleInstanceArgs =
        builder.createSRV(culling.indirectDrawArgs, makeStructuredBufferSRVDesc(kIndirectArgStride, indirectArgCount));
    cull.gHZB = hzbHistoryPrev;
    cull.gPointClampSampler = renderer.m_clampPointSampler.get();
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
        if (settings.enableHZBOcclusion && !settings.freezeCulling && hasValidHzbHistory && (shadedView != nullptr) &&
            shadedView->hasPrevViewProjection)
        {
            flags |= ClusterCullFlags::HZB;
        }
    }
    if (viewData.useSwRaster)
    {
        flags |= ClusterCullFlags::SplitSwRaster;
    }
    math::Matrix4x4F cullVP{};
    gp::Float32 cullCamPos[3]{};
    if (shadedView != nullptr)
    {
        const bool isFrozen = settings.freezeCulling && renderer.m_hasFrozenCullCamera;
        cullVP = isFrozen ? renderer.m_frozenCullViewProj : shadedView->viewProjection;
        gp::memory::copyMemory(
            cullCamPos, isFrozen ? renderer.m_frozenCullCameraPos : shadedView->cameraPosition, sizeof(cullCamPos)
        );
    }
    cull.globals = makeClusterCullGlobals(
        cullVP,
        prevUnjitteredVP,
        cullCamPos,
        viewData.width,
        viewData.height,
        hzbWidth,
        hzbHeight,
        hzbMipCount,
        flags,
        maxVisibleClusters,
        false
    );
    const gp::rdg::RDGComputeShader cullShader{
        passResources.shaders, passResources.pipelines, settings.shaders.clusterCullCS, renderer.m_clusterCullPipeline
    };
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ClusterCull",
        cull,
        cullShader,
        gp::rdg::RDGGroupCount{ cullInstanceCount, 1u, 1u },
        RDGPassFlags::AsyncCompute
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

    BuildHzbShaderParams hzbParams{};
    hzbParams.globals = makeBuildHzbParams(width, height, hzbWidth, hzbHeight);
    hzbParams.gSceneDepth = sceneDepth;
    gp::rdg::RDGUAVHandle* const mipSlots[] = { &hzbParams.gHZBMip0, &hzbParams.gHZBMip1,  &hzbParams.gHZBMip2,
                                                &hzbParams.gHZBMip3, &hzbParams.gHZBMip4,  &hzbParams.gHZBMip5,
                                                &hzbParams.gHZBMip6, &hzbParams.gHZBMip7,  &hzbParams.gHZBMip8,
                                                &hzbParams.gHZBMip9, &hzbParams.gHZBMip10, &hzbParams.gHZBMip11,
                                                &hzbParams.gHZBMip12 };
    for (gp::UInt32 mip = 0u; mip < hzbMipCount; ++mip)
    {
        *mipSlots[mip] = builder.createUAV(hzb, makeTexture2DMipUAVDesc(mip));
    }
    // Bind distinct 1x1 dummy slices to unused trailing shader mip slots so every UAV slot has a unique
    // subresource (no UAV aliasing in ValidationRHI, valid VkImageView in every Vulkan descriptor slot).
    for (gp::UInt32 mip = hzbMipCount; mip < kMaxHzbMipCount; ++mip)
    {
        const gp::rhi::view::ViewDesc dummySliceDesc = gp::rhi::view::ViewDesc::createTextureUAV()
                                                           .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
                                                           .setMipLevel(0u)
                                                           .setArrayRange(static_cast<gp::UInt16>(mip), 1u)
                                                           .asViewDesc();
        *mipSlots[mip] = builder.createUAV(hzbDummyMips, dummySliceDesc);
    }
    hzbParams.gSpdCounter =
        builder.createUAV(spdCounter, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u));
    const gp::rdg::RDGComputeShader hzbShader{
        passResources.shaders, passResources.pipelines, settings.shaders.buildHzbCS, renderer.m_buildHzbPipeline
    };
    const gp::rdg::RDGGroupCount hzbGroups =
        (shadedView != nullptr)
            ? gp::rdg::RDGGroupCount{ hzbParams.globals.spdParams[2], hzbParams.globals.spdParams[3], 1u }
            : gp::rdg::RDGGroupCount{ 0u, 1u, 1u };
    static_cast<void>(
        gp::rdg::addComputePass(builder, passName, hzbParams, hzbShader, hzbGroups, RDGPassFlags::AsyncCompute)
    );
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
    const gp::UInt32 indirectViewStride = culling.indirectViewStride;

    InstanceCullParams cull{};
    const gp::UInt32 sceneInstanceCount = makeInstanceCullViews(builder, culling, cull);
    const gp::UInt32 drawCount = (shadedView != nullptr) ? sceneInstanceCount : 0u;
    fillInstanceCullGlobals(
        (shadedView != nullptr) ? shadedView->viewProjection : math::Matrix4x4F{},
        drawCount,
        settings.enableGPUCulling,
        settings.enableGPUCulling && settings.enableHZBOcclusion && (shadedView != nullptr),
        hzbWidth,
        hzbHeight,
        hzbMipCount,
        indirectViewStride,
        true,
        cull.globals
    );
    cull.gHZB = hzbPass1;
    cull.gPointClampSampler = renderer.m_clampPointSampler.get();
    const gp::rdg::RDGComputeShader cullShader{
        passResources.shaders, passResources.pipelines, settings.shaders.instanceCullCS, renderer.m_instanceCullPipeline
    };
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "InstanceCullPass2",
        cull,
        cullShader,
        gp::rdg::RDGGroupCount{ (drawCount > 0u) ? getGroupCount(drawCount, 64u) : 0u, 1u, 1u }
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
        const math::Matrix4x4F& cullVP = (settings.freezeCulling && renderer.m_hasFrozenCullCamera)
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

        const ClusterDagTraverseParams pass2Params = buildClusterDagTraverseParams(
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
        addClusterDagTraversalPasses(
            builder,
            renderer.getClusterDagTraversalShaders(settings),
            passResources,
            shadedView,
            culling,
            hzbPass1,
            pass2Params,
            ClusterDagNodeList::OccludedNodes
        );

        // Gather the traverse counters and the HW / SW cluster counts into this frame's readback slot.
        if (!renderer.m_dagStatsReadback.isValid())
        {
            static_cast<void>(renderer.m_dagStatsReadback.initialize(
                gp::rhi::command::getImmediateCommandList(),
                "ClusterDagStatsReadback",
                static_cast<gp::UInt32>(sizeof(ClusterDagStatsReadbackPayload))
            ));
        }
        const RDGBufferHandle statsSlot = renderer.m_dagStatsReadback.importNextSlot(builder);
        if (statsSlot.isValid())
        {
            constexpr gp::UInt64 kTraverseBytes = sizeof(ClusterDagTraverseStats);
            constexpr gp::UInt64 kCountBytes = sizeof(gp::UInt32);
            static_cast<void>(
                gp::rdg::addCopyBufferPass(builder, culling.clusterStats, 0u, statsSlot, 0u, kTraverseBytes)
            );
            static_cast<void>(gp::rdg::addCopyBufferPass(
                builder, culling.clusterIndirectCounts, 0u, statsSlot, kTraverseBytes, kCountBytes
            ));
            static_cast<void>(gp::rdg::addCopyBufferPass(
                builder,
                culling.swIndirectArgs,
                kSwRasterArgsClusterCountIndex * kCountBytes,
                statsSlot,
                kTraverseBytes + kCountBytes,
                kCountBytes
            ));
        }
        return;
    }
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));

    ClusterCullShaderParams cull{};
    const gp::UInt32 cullInstanceCount = makeClusterCullViews(builder, culling, shadedView, cull);
    cull.gVisibleInstanceArgs = builder.createSRV(
        culling.disoccludedIndirectArgs, makeStructuredBufferSRVDesc(kIndirectArgStride, culling.indirectViewStride)
    );
    cull.gHZB = hzbPass1;
    cull.gPointClampSampler = renderer.m_clampPointSampler.get();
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
    if (viewData.useSwRaster)
    {
        flags |= ClusterCullFlags::SplitSwRaster;
    }
    math::Matrix4x4F cullVP{};
    gp::Float32 cullCamPos[3]{};
    if (shadedView != nullptr)
    {
        const bool isFrozen = settings.freezeCulling && renderer.m_hasFrozenCullCamera;
        cullVP = isFrozen ? renderer.m_frozenCullViewProj : shadedView->viewProjection;
        gp::memory::copyMemory(
            cullCamPos, isFrozen ? renderer.m_frozenCullCameraPos : shadedView->cameraPosition, sizeof(cullCamPos)
        );
    }
    cull.globals = makeClusterCullGlobals(
        cullVP,
        cullVP,
        cullCamPos,
        viewData.width,
        viewData.height,
        hzbWidth,
        hzbHeight,
        hzbMipCount,
        flags,
        culling.maxVisibleClusters,
        true
    );
    // Pass 2 covers both the disoccluded instances (one group each) and the Pass-1-occluded clusters (row y = 1).
    const gp::UInt32 occludedGroups = getGroupCount(culling.maxVisibleClusters, kClusterCullGroupSize);
    const gp::UInt32 groupsX = (cullInstanceCount > occludedGroups) ? cullInstanceCount : occludedGroups;
    const gp::rdg::RDGComputeShader cullShader{
        passResources.shaders, passResources.pipelines, settings.shaders.clusterCullCS, renderer.m_clusterCullPipeline
    };
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ClusterCullPass2",
        cull,
        cullShader,
        gp::rdg::RDGGroupCount{ (cullInstanceCount > 0u) ? groupsX : 0u, 2u, 1u },
        RDGPassFlags::NeverCull
    ));
}

ClusterDagTraversalShaders
    DeferredRenderer::getClusterDagTraversalShaders(const DeferredRendererSettings& settings) const noexcept
{
    ClusterDagTraversalShaders shaders{};
    shaders.seedPipeline = m_clusterDagSeedPipeline;
    shaders.traversePipeline = m_clusterDagTraversePipeline;
    shaders.seedShader = settings.shaders.clusterDagSeedCS;
    shaders.traverseShader = settings.shaders.clusterDagTraverseCS;
    shaders.pointClampSampler = m_clampPointSampler.get();
    return shaders;
}

void DeferredRenderer::addClusterDagShadowViewPass(
    gp::rdg::RDGBuilder& builder,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const gp::UInt32 cascadeIndex,
    const math::Matrix4x4F& cascadeViewProj,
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
            maxClusters * static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
            static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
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
    createClusterDagQueueBuffers(builder, ClusterDagTraversalView::Shadow, maxQueue, shadowCulling);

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
    const ClusterDagTraverseParams shadowParams = buildClusterDagTraverseParams(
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
    const ClusterDagTraversalShaders dagShaders = getClusterDagTraversalShaders(settings);
    addClusterDagSeedPass(
        builder, "ShadowClusterDagSeed", dagShaders, passResources, shadedView, shadowCulling, shadowParams
    );
    addClusterDagTraversalPasses(
        builder,
        dagShaders,
        passResources,
        shadedView,
        shadowCulling,
        dummyHzb,
        shadowParams,
        ClusterDagNodeList::Instances
    );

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
