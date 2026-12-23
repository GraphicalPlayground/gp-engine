// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file CullingPasses.cpp
/// @brief Culling stage entry (`addCullingPasses`): orders the GPU-driven culling of one frame, publishing
///        `CullingData`. Every pass it adds lives with its domain:
///
///        | Step                                   | Owner                                          |
///        | :------------------------------------- | :--------------------------------------------- |
///        | Hi-Z history rotation + import         | `culling/HzbPasses`                            |
///        | GPU Scene sync, `SceneUpload`, scatter | `culling/SceneUploadPasses`                    |
///        | Scene extension update + pre-render    | `scene/extensions/SceneExtensionRegistry`      |
///        | `InstanceCull` (Pass 1)                | `culling/InstanceCullingPasses`                |
///        | Geometry pool + page streaming binds   | `culling/SceneUploadPasses`, `streaming/PageStreamingPasses` |
///        | `ClusterCull` or cluster DAG (Pass 1)  | `virtualgeometry/ClusterCullingPasses`,
///        `virtualgeometry/ClusterDagPasses` |
///
/// @details Pass 2 (`InstanceCullPass2`, `ClusterCullPass2` or the DAG's Pass 2) and the final `BuildHZB` are added by
///          the geometry and Hi-Z stages, after the depth they test against exists.

#include "builder/RDGBuilder.hpp"
#include "culling/CullingViewSetup.hpp"
#include "culling/HzbPasses.hpp"
#include "culling/InstanceCullingPasses.hpp"
#include "culling/SceneUploadPasses.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGHost.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/GpuTlsfCopyPass.hpp"
#include "resources/RDGResourcePool.hpp"
#include "scene/RenderScene.hpp"   // IWYU pragma: keep
#include "virtualgeometry/ClusterCullingPasses.hpp"
#include "virtualgeometry/ClusterDagPasses.hpp"
#include "virtualgeometry/streaming/PageStreamingFrameData.hpp"
#include "virtualgeometry/streaming/PageStreamingPasses.hpp"

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addCullingPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "Culling");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const ShadedView* const shadedView = viewData.view;
    const bool hasView = shadedView != nullptr;
    // Pass 1 culls the culling camera against the previous frame's Hi-Z.
    const CullingViewParams pass1View =
        makeMainCullingView(viewData, viewData.cullViewProj, viewData.prevUnjitteredViewProj);

    const gp::rdg::RDGResourcePool* pool = nullptr;
    if (renderer.m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& hostPool = renderer.m_host->getResourcePool();
        rotateHzbHistory(
            hostPool,
            pass1View.hzbWidth,
            pass1View.hzbHeight,
            renderer.m_hzbHistoryWidth,
            renderer.m_hzbHistoryHeight,
            renderer.m_pendingHzbHistory,
            renderer.m_hzbHistory
        );
        pool = &hostPool;
    }
    readClusterDagStats(renderer.m_dagStatsReadback, builder.getFrameIndex(), renderer.m_clusterDagStats);

    // GPU Scene: mirror the host's scene (via dirty ranges, auto-growing past 4096), then run LOD selection.
    GpuScene& gpuScene = *renderer.m_gpuScene;
    const bool hasGpuScene = gpuScene.initialize();
    const bool hasSceneView = hasGpuScene && hasView;
    bool wantsClusterDag = false;
    // Hardware ray tracing consumers this frame: they need the TLAS and, for skinned instances, a posed BLAS.
    const bool wantsGiHwrt = settings.enableGiHardwareRayTracing && requiresGiSceneState(viewData.giMethod) &&
                             gp::rhi::getRHIGlobals().rayTracing.supported &&
                             gp::rhi::getRHIGlobals().rayTracing.supportsInlineRayTracing;
    const bool wantsRayTracing = viewData.usePathTracing || wantsGiHwrt;
    if (hasSceneView)
    {
        // Skinning poses first: the GPU Scene packs skinned draws against the copies it allocates.
        SkinningView skinningView{};
        skinningView.cameraPosition[0] = viewData.cullCameraPosition[0];
        skinningView.cameraPosition[1] = viewData.cullCameraPosition[1];
        skinningView.cameraPosition[2] = viewData.cullCameraPosition[2];
        skinningView.tanHalfFov = viewData.cullTanHalfFov;
        SkinningSettings skinningSettings = readSkinningSettings();
        skinningSettings.isEnabled = skinningSettings.isEnabled && renderer.m_skinVerticesPipeline.isValid() &&
                                     settings.shaders.skinVerticesCS.isValid();
        skinningSettings.wantsRayTracing = wantsRayTracing;
        renderer.m_skinning.update(*shadedView->scene, *shadedView->resources, skinningView, skinningSettings);
        gpuScene.sync(*shadedView->scene, *shadedView->resources, &renderer.m_skinning);
        wantsClusterDag = settings.enableClusterRasterization && settings.useClusterDag &&
                          gpuScene.hasAllClusterDags() && settings.shaders.clusterDagSeedCS.isValid() &&
                          settings.shaders.clusterDagTraverseCS.isValid() &&
                          settings.shaders.clusterDagRetestClustersCS.isValid();
        // When continuous Cluster DAG traversal is active, keep `instanceData.vertexOffsets` anchored at LOD 0
        // because all DAG clusters index directly into LOD 0's fetch-reordered GPU vertex streams.
        gpuScene.updateLodSelection(
            *shadedView->scene,
            *shadedView->resources,
            viewData.cullCameraPosition,
            viewData.cullTanHalfFov,
            viewData.height,
            settings.lodErrorThresholdPx,
            wantsClusterDag ? false : settings.enableClusterLod,
            wantsClusterDag ? 0 : settings.forcedClusterLod
        );

        // Scene extensions see the synchronized GPU Scene, and publish their bindings before any culling pass reads
        // them.
        renderer.m_sceneCullingExtension.setEnabled(isSpatialHashCullingEnabled());
        renderer.m_rayTracingSceneExtension.setEnabled(wantsRayTracing);
        renderer.m_rayTracingSceneExtension.setFullDetail(viewData.usePathTracing && viewData.isPathTracingReference);
        ClusterRayTracingView rtView{};
        rtView.cameraPosition[0] = viewData.cullCameraPosition[0];
        rtView.cameraPosition[1] = viewData.cullCameraPosition[1];
        rtView.cameraPosition[2] = viewData.cullCameraPosition[2];
        rtView.projScale = (viewData.cullTanHalfFov > 0.0f)
                               ? static_cast<gp::Float32>(viewData.height) / (2.0f * viewData.cullTanHalfFov)
                               : 0.0f;
        rtView.pixelThreshold = gp::math::max(settings.lodErrorThresholdPx, 0.05f);
        const gp::rdg::RDGComputeShader streamOutShader{ viewData.resources.shaders,
                                                         viewData.resources.pipelines,
                                                         settings.shaders.clusterStreamOutCS,
                                                         renderer.m_clusterStreamOutPipeline };
        renderer.m_rayTracingSceneExtension.setClusterRayTracingFrame(rtView, streamOutShader);
        renderer.m_giSceneExtension.setMethod(viewData.giMethod);
        renderer.m_sceneExtensions.onSceneUpdate(*shadedView->scene, *shadedView->resources, gpuScene);
        const RenderFrameInputs& frameInputs = builder.getBlackboard().get<RenderFrameInputs>();
        renderer.m_sceneExtensions.preRender(builder, gp::ConstVectorView<RenderView>(&frameInputs.view, 1u));
    }
    const gp::UInt32 instanceCount = hasSceneView ? gpuScene.getInstanceCount() : 0u;
    // Budgeted GPU TLSF defrag of the instance payload: repacks before the counts, so moved draws upload headers only.
    const bool defragsPayload = hasGpuScene && renderer.m_gpuTlsfCopyPipeline.isValid() &&
                                settings.shaders.gpuTlsfCopyCS.isValid() && getPayloadDefragBudget() > 0u;
    if (defragsPayload)
    {
        static_cast<void>(gpuScene.compactPayload(getPayloadDefragBudget()));
    }
    SceneUploadCounts uploadCounts{};
    uploadCounts.recordCount = hasGpuScene ? gpuScene.getDirtyCount() : 0u;
    uploadCounts.payloadSize = hasGpuScene ? gpuScene.getDirtyPayloadSize() : 0u;
    uploadCounts.materialCount = (hasGpuScene && gpuScene.hasDirtyMaterials()) ? gpuScene.getMaterialCount() : 0u;
    uploadCounts.dagInstanceCount =
        (hasGpuScene && gpuScene.hasDirtyDagInstances()) ? gpuScene.getDagInstanceCount() : 0u;

    // DAG shadows make the cascades extra views of the main traversal, so the shared cluster lists need their slices.
    const bool wantsClusterDagShadows = wantsClusterDag && settings.useClusterDagShadows &&
                                        renderer.m_clusterShadowPipeline.isValid() &&
                                        settings.shaders.clusterGeometryVS.isValid();
    const gp::UInt32 clusterViewSlices = wantsClusterDagShadows ? (1u + DeferredRenderer::kShadowCascadeCount) : 1u;

    CullingData& culling = builder.getBlackboard().create<CullingData>();
    createInstanceCullingBuffers(builder, instanceCount, culling);
    culling.hzbSpdCounter = createHzbSpdCounter(builder);
    createClusterCullingBuffers(builder, instanceCount, clusterViewSlices, culling);
    culling.gpuSceneCapacity = hasGpuScene ? gpuScene.getCapacity() : GpuScene::kInitialCapacity;
    culling.materialTableCapacity = hasGpuScene ? gpuScene.getMaterialCapacity() : GpuScene::kInitialMaterialCapacity;
    culling.gpuMessages = viewData.gpuMessages;

    bool hasHzbHistory = false;
    const RDGTextureHandle hzbHistory = importHzbHistory(builder, pool, renderer.m_hzbHistory, hasHzbHistory);
    const bool hasUsableHzb = hasHzbHistory && hasView && shadedView->hasPrevViewProjection;

    // Wave 0 + 1: dirty data and counter resets (`SceneUpload`), then records into every GPU Scene buffer.
    if (hasGpuScene)
    {
        const GpuSceneUploadBuffers upload = importGpuScene(builder, gpuScene, culling);
        culling.dagInstanceCount = hasView ? gpuScene.getDagInstanceCount() : 0u;
        if (defragsPayload)
        {
            // Declared before the scatter, so this frame's dirty slices land after the moves.
            const gp::rdg::RDGComputeShader copyShader{ viewData.resources.shaders,
                                                        viewData.resources.pipelines,
                                                        settings.shaders.gpuTlsfCopyCS,
                                                        renderer.m_gpuTlsfCopyPipeline };
            addGpuTlsfCopyPass(
                builder,
                copyShader,
                culling.instancePayload,
                gpuScene.getPayloadStore().getCapacity(),
                gpuScene.getPayloadCopyPlan()
            );
        }
        addSceneUploadPass(builder, gpuScene, upload, culling, uploadCounts);
        const gp::rdg::RDGComputeShader scatterShader{ viewData.resources.shaders,
                                                       viewData.resources.pipelines,
                                                       settings.shaders.sceneScatterUploadCS,
                                                       renderer.m_sceneScatterUploadPipeline };
        addSceneScatterUploadPass(builder, scatterShader, upload, uploadCounts.recordCount, culling);
    }

    // Wave 2a: SpatialHashCull (async) when `r.Culling.SpatialHash` is active, walking occupied 8^3 blocks against
    // batched main + cascade culling volumes to emit candidate draw slots.
    const SpatialHashFrameData* activeSpatialHash = nullptr;
    if (hasSceneView && renderer.m_spatialHashCullPipeline.isValid() && settings.shaders.spatialHashCullCS.isValid())
    {
        const SpatialHashFrameData* const spatialHash = builder.getBlackboard().tryGet<SpatialHashFrameData>();
        if (spatialHash != nullptr && spatialHash->isEnabled)
        {
            rendercore::SpatialHashCullingVolumeGpu gpuVolumes[1u + DeferredRenderer::kShadowCascadeCount]{};
            const SpatialHashCullingVolume mainVol =
                SpatialHashCullingVolume::fromViewProjection(viewData.cullViewProj, 0u, 0u);
            gpuVolumes[0] = mainVol.toGpu();
            for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
            {
                const SpatialHashCullingVolume cascadeVol =
                    SpatialHashCullingVolume::fromViewProjection(viewData.shadowCullViewProj[c], 1u, 1u + c);
                gpuVolumes[1u + c] = cascadeVol.toGpu();
            }
            const gp::rdg::RDGComputeShader spatialHashShader{ viewData.resources.shaders,
                                                               viewData.resources.pipelines,
                                                               settings.shaders.spatialHashCullCS,
                                                               renderer.m_spatialHashCullPipeline };
            addSpatialHashCullPass(
                builder,
                *spatialHash,
                spatialHashShader,
                gp::ConstVectorView<rendercore::SpatialHashCullingVolumeGpu>(
                    gpuVolumes, 1u + DeferredRenderer::kShadowCascadeCount
                )
            );
            activeSpatialHash = spatialHash;
        }
    }

    // Wave 2: InstanceCull (Pass 1, async), feeding the shadow cascades and the Pass 1 depth pre-pass, and recording
    // the Pass-1-occluded draws for InstanceCullPass2.
    InstanceCullPassDesc instanceCull{};
    instanceCull.shader = gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                                     viewData.resources.pipelines,
                                                     settings.shaders.instanceCullCS,
                                                     renderer.m_instanceCullPipeline };
    instanceCull.pointClampSampler = renderer.m_clampPointSampler.get();
    instanceCull.view = pass1View;
    instanceCull.hzb = hzbHistory;
    instanceCull.cascadeViewProj = viewData.shadowCullViewProj;
    instanceCull.hasView = hasView;
    instanceCull.enableFrustum = settings.enableGPUCulling;
    instanceCull.enableHzb = settings.canCullWithHzb() && hasUsableHzb;
    instanceCull.useSpatialHashCandidates = (activeSpatialHash != nullptr) && settings.enableGPUCulling;
    instanceCull.spatialHash = activeSpatialHash;
    instanceCull.pass = CullPass::Pass1;
    addInstanceCullPass(builder, culling, instanceCull);

    if (hasSceneView)
    {
        importGeometryPool(builder, shadedView->resources->getGeometryPool(), culling);
        // Poses the skinned copies (and refits their BLAS) before any pass reads the pool.
        const gp::rdg::RDGComputeShader skinVerticesShader{ viewData.resources.shaders,
                                                            viewData.resources.pipelines,
                                                            settings.shaders.skinVerticesCS,
                                                            renderer.m_skinVerticesPipeline };
        static_cast<void>(
            renderer.m_skinning.addPasses(builder, skinVerticesShader, culling.positions, culling.tangentFrames)
        );
        bindPageStreaming(builder, builder.getBlackboard().tryGet<PageStreamingFrameData>(), culling);
        culling.allInstancesHaveMeshlets = gpuScene.hasAllMeshlets();
        culling.useClusterDag = wantsClusterDag && culling.clusterNodes.isValid() && culling.clusterGroups.isValid() &&
                                culling.clusterSourceGroups.isValid() && culling.clusterPageFixups.isValid() &&
                                culling.dagInstances.isValid() && culling.dagInstanceCount > 0u &&
                                culling.meshlets.isValid() && culling.meshletBounds.isValid();
        culling.useClusterDagShadows = culling.useClusterDag && wantsClusterDagShadows &&
                                       culling.meshletVertices.isValid() && culling.meshletTriangles.isValid();
    }

    // Wave 2b: cluster culling (Pass 1): the continuous cluster DAG traversal when every instance has a cooked DAG,
    // otherwise the flat per-instance `ClusterCull`.
    if (culling.useClusterDag)
    {
        // Every view walks its own frontier through the shared queues, so they scale with the view slices.
        createClusterDagQueueBuffers(builder, culling.getVisibleClusterCapacity(), culling);
        if (culling.usePageStreaming)
        {
            // The traversal writes page requests: `PageStreamingExtension::postRender` queues the slot for readback.
            builder.getBlackboard().get<PageStreamingFrameData>().isFeedbackWritten = true;
        }
        // The spatial hash seeds the roots too: only instances with a surviving draw slot are traversed. Off without
        // the DAG frustum test, where every root is kept and the hash would drop visible ones.
        if (activeSpatialHash != nullptr && activeSpatialHash->candidateMask.isValid() &&
            renderer.m_clusterDagSeedCullPipeline.isValid() && settings.enableGPUCulling &&
            settings.enableClusterFrustumCull)
        {
            constexpr gp::UInt32 kRecordStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord));
            culling.dagSourceInstances = culling.dagInstances;
            culling.dagSeedMask = activeSpatialHash->candidateMask;
            culling.dagSeedMaskWordCount = activeSpatialHash->candidateMaskWordCount;
            culling.dagInstances = builder.createBuffer(
                "ClusterDag.SeedInstances",
                gp::rhi::resource::BufferCreateDesc::create(
                    "ClusterDag.SeedInstances",
                    culling.dagInstanceCount * kRecordStride,
                    kRecordStride,
                    gp::rhi::resource::BufferUsageFlags::ShaderResource |
                        gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
                        gp::rhi::resource::BufferUsageFlags::StructuredBuffer
                )
            );
        }
        ClusterDagCullDesc desc = makeMainClusterDagCullDesc(viewData, culling, pass1View, hzbHistory, hasUsableHzb);
        desc.shaders = renderer.getClusterDagTraversalShaders(
            settings, makeClusterDagTraverseDomain(desc.views, desc.viewCount, CullPass::Pass1)
        );
        addClusterDagCullPasses(builder, culling, desc, CullPass::Pass1);
        return;
    }
    renderer.m_clusterDagStats.isActive = false;

    ClusterCullPassDesc clusterCull{};
    clusterCull.shader = gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                                    viewData.resources.pipelines,
                                                    settings.shaders.clusterCullCS,
                                                    renderer.m_clusterCullPipeline };
    clusterCull.pointClampSampler = renderer.m_clampPointSampler.get();
    clusterCull.shadedView = shadedView;
    clusterCull.view = pass1View;
    clusterCull.flags = getMainClusterCullFlags(viewData, hasUsableHzb);
    clusterCull.hzb = hzbHistory;
    clusterCull.pass = CullPass::Pass1;
    addClusterCullPass(builder, culling, clusterCull);
}

}   // namespace gp::renderer
