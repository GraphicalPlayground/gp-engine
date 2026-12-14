// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ShadowPasses.cpp
/// @brief Shadow stage: four directional cascaded shadow maps, each an independent indirect depth-only raster view.
/// @details The cascade matrices are computed during frame setup (`computeShadowCascades()` in
///          `shadows/ShadowCascades.hpp`), not here: GPU culling runs before this stage and already needs them to
///          build each cascade's indirect draw list.

#include "builder/RDGBuilder.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "shadows/vsm/VsmCache.hpp"
#include "shadows/vsm/VsmClipmap.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Pass names for the four directional shadow cascades.
constexpr const char* kShadowCascadeNames[DeferredRenderer::kShadowCascadeCount] = {
    "ShadowCascade0", "ShadowCascade1", "ShadowCascade2", "ShadowCascade3"
};

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addShadowPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "Shadows");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const math::Matrix4x4F(&cascadeVP)[kShadowCascadeCount] = viewData.cascadeViewProj;
    const gp::UInt32 shadowMapSize = viewData.shadowMapSize;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const RDGBufferHandle indirectDrawArgs = culling.indirectDrawArgs;
    const RDGBufferHandle indirectDrawCounts = culling.indirectDrawCounts;

    ShadowData& shadows = builder.getBlackboard().create<ShadowData>();
    shadows.mapSize = shadowMapSize;

    // P4.1: Virtual Shadow Maps physical page pool (`Texture2DArray` with dynamic + static slices) behind
    // `r.Shadow.Virtual.Enable`. CSM remains the active default shadow path until P4.4-P4.6 complete VSM raster &
    // projection.
    VsmFrameData& vsmFrame = builder.getBlackboard().create<VsmFrameData>();
    if (viewData.useVirtualShadowMaps)
    {
        const bool needsRecreate =
            !renderer.m_vsmPagePool || !renderer.m_vsmPagePool->isValid() ||
            (renderer.m_vsmPagePool->getStats().maxPhysicalPages != viewData.vsmMaxPhysicalPages);
        if (needsRecreate)
        {
            if (renderer.m_vsmPagePool)
            {
                renderer.m_vsmPagePool->releaseGpuResources();
            }
            VsmPoolDesc poolDesc{};
            poolDesc.maxVirtualMaps = kVsmDefaultMaxVirtualMaps;
            poolDesc.maxPhysicalPages = viewData.vsmMaxPhysicalPages;
            poolDesc.enableStaticCache = true;
            poolDesc.allocateGpuBuffers = true;
            renderer.m_vsmPagePool = gp::makeUnique<VsmPhysicalPagePool>(poolDesc);
            for (VsmClipmapLevelState& state: renderer.m_vsmClipmapStates)
            {
                state = VsmClipmapLevelState{};
            }
        }

        if (renderer.m_vsmPagePool && renderer.m_vsmPagePool->isValid())
        {
            renderer.m_vsmPagePool->beginFrame(builder.getFrameIndex());
            if (shadedView != nullptr)
            {
                const math::Vector3F sunDir{ shadedView->sunDirection[0],
                                             shadedView->sunDirection[1],
                                             shadedView->sunDirection[2] };
                const math::Vector3F camPos{ shadedView->cameraPosition[0],
                                             shadedView->cameraPosition[1],
                                             shadedView->cameraPosition[2] };
                const Float32 baseHalfExtent = gp::math::max(settings.shadowMaxDistance * 0.25f, 4.0f);
                static_cast<void>(updateVsmSceneLights(
                    *renderer.m_vsmPagePool,
                    sunDir,
                    camPos,
                    baseHalfExtent,
                    kShadowCascadeCount,
                    renderer.m_vsmClipmapStates,
                    shadedView->analyticLights
                ));
            }
            if (renderer.m_gpuScene)
            {
                static_cast<void>(invalidateVsmCacheFromGpuScene(*renderer.m_vsmPagePool, *renderer.m_gpuScene));
            }
            vsmFrame = renderer.m_vsmPagePool->importIntoGraph(builder);
            renderer.m_vsmPoolStats = renderer.m_vsmPagePool->getStats();
            renderer.m_vsmPoolStats.isEnabled = vsmFrame.isEnabled;
        }
        else
        {
            renderer.m_vsmPoolStats = VsmPoolStats{};
            renderer.m_vsmPoolStats.isEnabled = false;
        }
    }
    else
    {
        renderer.m_vsmPoolStats = renderer.m_vsmPagePool ? renderer.m_vsmPagePool->getStats() : VsmPoolStats{};
        renderer.m_vsmPoolStats.isEnabled = false;
    }

    RDGTextureHandle(&shadowCascades)[kShadowCascadeCount] = shadows.cascades;
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        const gp::rhi::resource::TextureDesc cascadeDesc =
            TextureCreateDesc::create2D(
                kShadowCascadeNames[c],
                static_cast<gp::Int32>(shadowMapSize),
                static_cast<gp::Int32>(shadowMapSize),
                gp::rhi::PixelFormat::D32_Float
            )
                .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
                .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthFar);
        shadowCascades[c] = builder.createTexture(kShadowCascadeNames[c], cascadeDesc);
    }

    // Wave 1: 4 directional shadow cascades (multi-view, indirect).
    // NG-502: with cluster DAG shadows, cascade `c` is view `1 + c` of the main traversal (`ClusterDagPasses.cpp`):
    // its clusters share the visible list, and its draws are slice `1 + c` of the cluster draw args.
    const bool useClusterDagShadows = culling.useClusterDagShadows;

    // Every cascade binds the same scene views; only the cluster views differ per cascade.
    const SceneGeometryViews sceneViews = createSceneGeometryViews(builder, culling, renderer.m_materialSampler.get());
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        const RDGBufferHandle cascadeArgs = useClusterDagShadows ? culling.clusterIndirectArgs : indirectDrawArgs;
        const RDGBufferHandle cascadeCounts = useClusterDagShadows ? culling.clusterIndirectCounts : indirectDrawCounts;

        GeometryPassData shadowData{};
        shadowData.resources = passResources;
        shadowData.view = shadedView;
        shadowData.viewProjection = cascadeVP[c];
        shadowData.pipeline = useClusterDagShadows ? renderer.m_clusterShadowPipeline : renderer.m_shadowPipeline;
        shadowData.vertexShader =
            useClusterDagShadows ? settings.shaders.clusterGeometryVS : settings.shaders.depthPrePassVS;
        shadowData.pixelShader = settings.shaders.depthPrePassPS;
        shadowData.indirectArgs = cascadeArgs;
        shadowData.indirectCounts = cascadeCounts;
        shadowData.viewSlot = 1u + c;
        shadowData.countSlot = useClusterDagShadows ? getClusterDagViewCountSlot(1u + c) : (1u + c);
        shadowData.indirectViewStride = useClusterDagShadows ? culling.maxVisibleClusters : culling.indirectViewStride;
        shadowData.width = shadowMapSize;
        shadowData.height = shadowMapSize;
        shadowData.useClusterPath = useClusterDagShadows;
        shadowData.geometry = sceneViews;
        if (useClusterDagShadows)
        {
            createClusterGeometryViews(builder, culling, cascadeArgs, false, shadowData.geometry);
        }

        const RDGTextureHandle cascadeTarget = shadowCascades[c];
        static_cast<void>(builder.addPass<GeometryPassData>(
            kShadowCascadeNames[c],
            RDGPassFlags::Raster,
            [cascadeTarget, cascadeArgs, cascadeCounts, &shadowData](
                RDGPassBuilder& passBuilder, GeometryPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.useIndirectArgsBuffer(cascadeArgs));
            static_cast<void>(passBuilder.useIndirectArgsBuffer(cascadeCounts));
            static_cast<void>(passBuilder.writeDepthStencil(
                cascadeTarget,
                RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::Store,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
            ));
            passData = shadowData;
            declareSceneGeometry(passBuilder, passData);
        },
            [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
        {
            if (passData.view != nullptr)
            {
                drawSceneGeometry(ctx, passData);
            }
        }
        ));
    }
}

}   // namespace gp::renderer
