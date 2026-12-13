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
    // NG-502: When continuous Cluster DAG shadows are active, traverse each cascade's ortho frustum through
    // `ClusterDagTraverse` using the main camera's LOD error metric so shadows share micropolygon LOD parity.
    const bool useClusterDagShadows = culling.useClusterDag && settings.useClusterDagShadows && shadedView != nullptr &&
                                      renderer.m_clusterShadowPipeline.isValid() &&
                                      settings.shaders.clusterGeometryVS.isValid() && culling.meshlets.isValid() &&
                                      culling.meshletVertices.isValid() && culling.meshletTriangles.isValid();

    // Every cascade binds the same scene views; only the cluster views differ per cascade.
    const SceneGeometryViews sceneViews = createSceneGeometryViews(builder, culling, renderer.m_materialSampler.get());
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        RDGBufferHandle cascadeVisClusters = culling.visibleClusters;
        RDGBufferHandle cascadeArgs = indirectDrawArgs;
        RDGBufferHandle cascadeCounts = indirectDrawCounts;
        if (useClusterDagShadows)
        {
            renderer.addClusterDagShadowViewPass(
                builder, viewData, culling, c, cascadeVP[c], cascadeVisClusters, cascadeArgs, cascadeCounts
            );
        }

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
        shadowData.viewSlot = useClusterDagShadows ? 0u : (1u + c);
        shadowData.countSlot = useClusterDagShadows ? kClusterCullCountSlotVisible : (1u + c);
        shadowData.indirectViewStride = useClusterDagShadows ? culling.maxVisibleClusters : culling.indirectViewStride;
        shadowData.width = shadowMapSize;
        shadowData.height = shadowMapSize;
        shadowData.useClusterPath = useClusterDagShadows;
        shadowData.geometry = sceneViews;
        if (useClusterDagShadows)
        {
            CullingData shadowCulling = culling;
            shadowCulling.visibleClusters = cascadeVisClusters;
            createClusterGeometryViews(builder, shadowCulling, cascadeArgs, false, shadowData.geometry);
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
