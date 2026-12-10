// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ShadowPasses.cpp
/// @brief Shadow stage: four directional cascaded shadow maps, each an independent indirect depth-only raster view.
/// @details The cascade matrices are computed during frame setup (`computeShadowCascades()`), not here: GPU culling
///          runs before this stage and already needs them to build each cascade's indirect draw list.

#include "builder/RDGBuilder.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "memory/Memory.hpp"
#include <cmath>

namespace gp::renderer::deferred
{

namespace
{

/// @brief Pass names for the four directional shadow cascades.
constexpr const char* kShadowCascadeNames[DeferredRenderer::kShadowCascadeCount] = {
    "ShadowCascade0", "ShadowCascade1", "ShadowCascade2", "ShadowCascade3"
};

}   // namespace

void computeShadowCascades(
    const ShadedView& view,
    const gp::UInt32 shadowMapSize,
    const gp::Float32 shadowMaxDistance,
    gp::Float32 (&outCascadeVP)[DeferredRenderer::kShadowCascadeCount][16],
    gp::Float32 (&outCascadeSplits)[4]
) noexcept
{
    const gp::Float32 nearPlane = (view.nearPlane > 0.001f) ? view.nearPlane : 0.1f;
    const gp::Float32 farPlane = (view.farPlane > nearPlane + 0.1f) ? view.farPlane : 100.0f;
    const gp::Float32 shadowFar = (shadowMaxDistance < farPlane) ? shadowMaxDistance : farPlane;
    const gp::Float32 clampedFar = (shadowFar > nearPlane + 0.5f) ? shadowFar : (nearPlane + 10.0f);

    // Practical logarithmic-linear split blend (lambda = 0.55).
    constexpr gp::Float32 kLambda = 0.55f;
    const gp::Float32 ratio = clampedFar / nearPlane;
    for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
    {
        const gp::Float32 p =
            static_cast<gp::Float32>(c + 1u) / static_cast<gp::Float32>(DeferredRenderer::kShadowCascadeCount);
        const gp::Float32 logSplit = nearPlane * std::pow(ratio, p);
        const gp::Float32 linSplit = nearPlane + (clampedFar - nearPlane) * p;
        outCascadeSplits[c] = linSplit + kLambda * (logSplit - linSplit);
    }

    // Reconstruct the 8 corners of the full camera frustum in world space.
    gp::Float32 nearCorners[4][3]{};
    gp::Float32 farCorners[4][3]{};
    constexpr gp::Float32 kNdcXY[4][2] = {
        { -1.0f, -1.0f },
        {  1.0f, -1.0f },
        { -1.0f,  1.0f },
        {  1.0f,  1.0f }
    };
    for (gp::UInt32 k = 0u; k < 4u; ++k)
    {
        transformPointPerspective(view.inverseViewProjection, kNdcXY[k][0], kNdcXY[k][1], 1.0f, nearCorners[k]);
        transformPointPerspective(view.inverseViewProjection, kNdcXY[k][0], kNdcXY[k][1], 0.0f, farCorners[k]);
    }

    // Light orthonormal basis: light travels along `forward = -sunDir`.
    gp::Float32 sx = view.sunDirection[0];
    gp::Float32 sy = view.sunDirection[1];
    gp::Float32 sz = view.sunDirection[2];
    const gp::Float32 sLen = gp::math::sqrt(sx * sx + sy * sy + sz * sz);
    if (sLen > 1e-5f)
    {
        sx /= sLen;
        sy /= sLen;
        sz /= sLen;
    }
    else
    {
        sx = 0.0f;
        sy = 1.0f;
        sz = 0.0f;
    }
    const gp::Float32 fx = -sx;
    const gp::Float32 fy = -sy;
    const gp::Float32 fz = -sz;

    const gp::Float32 upRefX = (gp::math::abs(fy) < 0.99f) ? 0.0f : 1.0f;
    const gp::Float32 upRefY = (gp::math::abs(fy) < 0.99f) ? 1.0f : 0.0f;
    const gp::Float32 upRefZ = 0.0f;

    gp::Float32 rx = fy * upRefZ - fz * upRefY;
    gp::Float32 ry = fz * upRefX - fx * upRefZ;
    gp::Float32 rz = fx * upRefY - fy * upRefX;
    const gp::Float32 rLen = gp::math::sqrt(rx * rx + ry * ry + rz * rz);
    if (rLen > 1e-6f)
    {
        rx /= rLen;
        ry /= rLen;
        rz /= rLen;
    }
    const gp::Float32 ux = ry * fz - rz * fy;
    const gp::Float32 uy = rz * fx - rx * fz;
    const gp::Float32 uz = rx * fy - ry * fx;

    const gp::Float32 invFrustumRange = 1.0f / (farPlane - nearPlane);
    const gp::Float32 mapSizeFloat = static_cast<gp::Float32>((shadowMapSize > 0u) ? shadowMapSize : 1024u);

    gp::Float32 prevSplit = nearPlane;
    for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
    {
        const gp::Float32 currSplit = outCascadeSplits[c];
        const gp::Float32 t0 = (prevSplit - nearPlane) * invFrustumRange;
        const gp::Float32 t1 = (currSplit - nearPlane) * invFrustumRange;
        prevSplit = currSplit;

        gp::Float32 corners[8][3]{};
        gp::Float32 center[3] = { 0.0f, 0.0f, 0.0f };
        for (gp::UInt32 k = 0u; k < 4u; ++k)
        {
            for (gp::UInt32 a = 0u; a < 3u; ++a)
            {
                corners[k][a] = nearCorners[k][a] + (farCorners[k][a] - nearCorners[k][a]) * t0;
                corners[k + 4u][a] = nearCorners[k][a] + (farCorners[k][a] - nearCorners[k][a]) * t1;
                center[a] += corners[k][a] + corners[k + 4u][a];
            }
        }
        center[0] *= 0.125f;
        center[1] *= 0.125f;
        center[2] *= 0.125f;

        gp::Float32 radius = 1.0f;
        for (gp::UInt32 k = 0u; k < 8u; ++k)
        {
            const gp::Float32 dx = corners[k][0] - center[0];
            const gp::Float32 dy = corners[k][1] - center[1];
            const gp::Float32 dz = corners[k][2] - center[2];
            const gp::Float32 dist = gp::math::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > radius)
            {
                radius = dist;
            }
        }
        // Round radius to 1/16m increments so rotation does not cause sub-texel swimming.
        radius = std::ceil(radius * 16.0f) / 16.0f;

        // Texel-snap center along light right/up axes.
        const gp::Float32 texelWorldSize = (2.0f * radius) / mapSizeFloat;
        const gp::Float32 projR = center[0] * rx + center[1] * ry + center[2] * rz;
        const gp::Float32 projU = center[0] * ux + center[1] * uy + center[2] * uz;
        const gp::Float32 projF = center[0] * fx + center[1] * fy + center[2] * fz;
        const gp::Float32 snappedR = gp::math::floor(projR / texelWorldSize) * texelWorldSize;
        const gp::Float32 snappedU = gp::math::floor(projU / texelWorldSize) * texelWorldSize;

        const gp::Float32 snappedCenter[3] = { rx * snappedR + ux * snappedU + fx * projF,
                                               ry * snappedR + uy * snappedU + fy * projF,
                                               rz * snappedR + uz * snappedU + fz * projF };

        constexpr gp::Float32 kCasterPullBack = 25.0f;
        const gp::Float32 eyeX = snappedCenter[0] + sx * (radius + kCasterPullBack);
        const gp::Float32 eyeY = snappedCenter[1] + sy * (radius + kCasterPullBack);
        const gp::Float32 eyeZ = snappedCenter[2] + sz * (radius + kCasterPullBack);

        // Right-handed light view matrix (`-forward` is +Z in view space, matching camera convention).
        gp::Float32 lightView[16]{};
        lightView[0] = rx;
        lightView[4] = ry;
        lightView[8] = rz;
        lightView[12] = -(rx * eyeX + ry * eyeY + rz * eyeZ);

        lightView[1] = ux;
        lightView[5] = uy;
        lightView[9] = uz;
        lightView[13] = -(ux * eyeX + uy * eyeY + uz * eyeZ);

        lightView[2] = -fx;
        lightView[6] = -fy;
        lightView[10] = -fz;
        lightView[14] = (fx * eyeX + fy * eyeY + fz * eyeZ);

        lightView[15] = 1.0f;

        const gp::Float32 orthoNear = 0.1f;
        const gp::Float32 orthoFar = 2.0f * radius + kCasterPullBack * 2.0f;
        gp::Float32 lightOrtho[16]{};
        lightOrtho[0] = 1.0f / radius;
        lightOrtho[5] = 1.0f / radius;
        lightOrtho[10] = 1.0f / (orthoFar - orthoNear);
        lightOrtho[14] = orthoFar / (orthoFar - orthoNear);
        lightOrtho[15] = 1.0f;

        multiplyColumnMajor(lightOrtho, lightView, outCascadeVP[c]);
    }
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addShadowPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::Float32(&cascadeVP)[kShadowCascadeCount][16] = viewData.cascadeViewProj;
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
        gp::memory::copyMemory(shadowData.viewProjection, cascadeVP[c], sizeof(shadowData.viewProjection));
        shadowData.pipeline = useClusterDagShadows ? renderer.m_clusterShadowPipeline : renderer.m_shadowPipeline;
        shadowData.vertexShader =
            useClusterDagShadows ? settings.shaders.clusterGeometryVS : settings.shaders.depthPrePassVS;
        shadowData.pixelShader = settings.shaders.depthPrePassPS;
        shadowData.sampler = renderer.m_materialSampler.get();
        shadowData.indirectArgs = cascadeArgs;
        shadowData.indirectCounts = cascadeCounts;
        shadowData.viewSlot = useClusterDagShadows ? 0u : (1u + c);
        shadowData.countSlot = useClusterDagShadows ? kClusterCullCountSlotVisible : (1u + c);
        shadowData.indirectViewStride = useClusterDagShadows ? culling.maxVisibleClusters : culling.indirectViewStride;
        shadowData.width = shadowMapSize;
        shadowData.height = shadowMapSize;
        shadowData.useClusterPath = useClusterDagShadows;

        const RDGTextureHandle cascadeTarget = shadowCascades[c];
        static_cast<void>(builder.addPass<GeometryPassData>(
            kShadowCascadeNames[c],
            RDGPassFlags::Raster,
            [cascadeTarget,
             cascadeArgs,
             cascadeCounts,
             cascadeVisClusters,
             useClusterDagShadows,
             &culling,
             &shadowData](RDGPassBuilder& passBuilder, GeometryPassData& passData) -> void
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
            passData.geometry = readSceneGeometry(passBuilder, culling);
            if (useClusterDagShadows)
            {
                CullingData shadowCulling = culling;
                shadowCulling.visibleClusters = cascadeVisClusters;
                readClusterGeometryViews(passBuilder, shadowCulling, cascadeArgs, false, passData.geometry);
            }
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
