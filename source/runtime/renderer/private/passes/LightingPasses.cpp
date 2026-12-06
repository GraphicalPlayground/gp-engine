// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file LightingPasses.cpp
/// @brief Lighting stage: procedural sky + IBL bake, tiled light culling, SSAO + bilateral blur (all async compute),
///        then the deferred PBR resolve that joins them. Publishes `LightingData`.
/// @details Reads only blackboard contracts: the G-buffer and depth (`SceneTextures`), the cascades (`ShadowData`), and
///          the camera / cascade matrices (`DeferredViewData`).

#include "commands/CommandList.hpp"
#include "DeferredRendererInternal.hpp"
#include "maths/vector/Vector4.hpp"
#include "RDGBuilder.hpp"
#include "RDGResourceResolver.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "VisibilityBuffer.hpp"
#include <cstring>

namespace gp::renderer::deferred
{

namespace
{

/// @brief Resolution of each quadrant of the 2x2 octahedral SkyIBL atlas (`256x256` total).
constexpr gp::UInt32 kIBLQuadrantSize = 128u;

/// @brief `$Globals` of `SkyIBL.hlsl`.
struct SkyIBLGlobals
{
    gp::Float32 sunDirection[4];
    gp::Float32 skyParams[4];
};

/// @brief `$Globals` of `LightCull.hlsl`.
struct LightCullGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::UInt32 grid[4];
    gp::Float32 lightPositionRadius[kMaxSceneLights][4];
};

/// @brief `$Globals` of `SSAO.hlsl`.
struct SSAOGlobals
{
    gp::Float32 viewProjection[16];
    gp::Float32 inverseViewProjection[16];
    gp::Float32 params[4];
};

/// @brief `$Globals` of `SSAOBlur.hlsl`.
struct SSAOBlurGlobals
{
    gp::Float32 params[4];
};

/// @brief `$Globals` of `DeferredLighting.hlsl`.
struct LightingGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 cascadeSplits[4];
    gp::Float32 shadowParams[4];
    gp::Float32 cameraPosition[4];
    gp::Float32 sunDirection[4];
    gp::UInt32 grid[4];
    gp::Float32 lightPositionRadius[kMaxSceneLights][4];
    gp::Float32 lightColorIntensity[kMaxSceneLights][4];
};

/// @brief Pass data of the procedural SkyIBL compute pass.
struct SkyIBLPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle skyIBL{};
};

/// @brief Pass data of the light-cull pass.
struct LightCullPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 inverseViewProjection[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle lightGrid{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief `$Globals` of `VisBufferTileClassify.hlsl`.
struct VisTileClassifyGlobals
{
    gp::UInt32 params[4];
};

/// @brief `$Globals` of `VisBufferShade.hlsl`.
struct VisShadeGlobals
{
    gp::Float32 viewProjection[16];
    gp::Float32 inverseViewProjection[16];
    gp::Float32 currUnjitteredViewProj[16];
    gp::Float32 prevUnjitteredViewProj[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 cascadeSplits[4];
    gp::Float32 shadowParams[4];
    gp::Float32 cameraPosition[4];
    gp::Float32 sunDirection[4];
    gp::UInt32 grid[4];
    gp::UInt32 shadeParams[4];
    GeometryPoolAddresses geometryPool{};
    gp::Float32 lightPositionRadius[kMaxSceneLights][4];
    gp::Float32 lightColorIntensity[kMaxSceneLights][4];
};

/// @brief Pass data of the Visibility Buffer tile indirect-args clear pass.
struct VisTileClearPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle tileIndirectArgs{};
};

/// @brief Pass data of the Visibility Buffer 8x8 tile material classification pass.
struct VisTileClassifyPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle visibilityBuffer{};
    RDGSRVHandle visibleClusters{};
    RDGSRVHandle materialTable{};
    RDGUAVHandle tileIndirectArgs{};
    RDGUAVHandle tileWorklists{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    gp::UInt32 maxTilesPerBin{ 0u };
};

/// @brief Pass data of the Visibility Buffer tile/material-binned indirect compute shading pass.
struct VisShadePassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 viewProjection[16]{};
    gp::Float32 inverseViewProjection[16]{};
    gp::Float32 currUnjitteredViewProj[16]{};
    gp::Float32 prevUnjitteredViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    gp::Float32 cascadeSplits[4]{};
    gp::Float32 shadowTexelSize{ 0.0f };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* materialSampler{ nullptr };
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle visibilityBuffer{};
    RDGSRVHandle visibleClusters{};
    RDGSRVHandle worldFromLocal{};
    RDGSRVHandle prevWorldFromLocal{};
    RDGSRVHandle instanceData{};
    RDGSRVHandle materialTable{};
    RDGSRVHandle tileWorklists{};
    RDGBufferHandle tileIndirectArgs{};
    RDGSRVHandle lightGrid{};
    RDGTextureHandle shadowCascades[DeferredRenderer::kShadowCascadeCount]{};
    RDGTextureHandle ssao{};
    RDGTextureHandle skyIBL{};
    RDGUAVHandle output{};
    RDGUAVHandle aovBaseColor{};
    RDGUAVHandle aovWorldNormal{};
    RDGUAVHandle aovRoughnessMetallic{};
    RDGUAVHandle aovLinearDepth{};
    RDGUAVHandle aovMotionVectors{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    gp::UInt32 maxTilesPerBin{ 0u };
};

/// @brief Pass data of the SSAO pass.
struct SSAOPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle output{};
    SSAOGlobals globals{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the SSAO bilateral blur pass.
struct SSAOBlurPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle ssaoRaw{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle output{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the lighting pass.
struct LightingPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 inverseViewProjection[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    gp::Float32 cascadeSplits[4]{};
    gp::Float32 shadowTexelSize{ 0.0f };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle gbuffers[4]{};
    RDGTextureHandle sceneDepth{};
    RDGSRVHandle lightGrid{};
    RDGTextureHandle shadowCascades[DeferredRenderer::kShadowCascadeCount]{};
    RDGTextureHandle ssao{};
    RDGTextureHandle skyIBL{};
    RDGUAVHandle output{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Copies the first `kMaxSceneLights` light spheres into a `float4` array.
gp::UInt32 packLightSpheres(const ShadedView& view, gp::Float32 (&outPositionRadius)[kMaxSceneLights][4]) noexcept
{
    const gp::UInt32 count = view.lightCount;
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        const ShadedPointLight& light = view.lights[i];
        outPositionRadius[i][0] = light.position[0];
        outPositionRadius[i][1] = light.position[1];
        outPositionRadius[i][2] = light.position[2];
        outPositionRadius[i][3] = light.radius;
    }
    return count;
}

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addLightingPasses(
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
    const gp::Float32(&jitteredVP)[16] = viewData.jitteredViewProj;
    const gp::Float32(&invJitteredVP)[16] = viewData.invJitteredViewProj;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
    const gp::Float32(&cascadeVP)[kShadowCascadeCount][16] = viewData.cascadeViewProj;
    const gp::Float32(&cascadeSplits)[4] = viewData.cascadeSplits;

    const SceneTextures& sceneTextures = builder.getBlackboard().get<SceneTextures>();
    const RDGTextureHandle sceneDepth = sceneTextures.sceneDepth;
    const RDGTextureHandle visibilityBuffer = sceneTextures.visibilityBuffer;
    const RDGTextureHandle gbufferA = sceneTextures.gbuffers[0];
    const RDGTextureHandle gbufferB = sceneTextures.gbuffers[1];
    const RDGTextureHandle gbufferC = sceneTextures.gbuffers[2];
    const RDGTextureHandle gbufferD = sceneTextures.gbuffers[3];
    const RDGTextureHandle linearDepth = sceneTextures.linearDepth;
    const RDGTextureHandle velocityBuffer = sceneTextures.velocity;
    const bool useVisBufferShading = visibilityBuffer.isValid() && !gbufferD.isValid();
    const CullingData& culling = builder.getBlackboard().get<CullingData>();

    const ShadowData& shadows = builder.getBlackboard().get<ShadowData>();
    const gp::UInt32 shadowMapSize = shadows.mapSize;
    const RDGTextureHandle(&shadowCascades)[kShadowCascadeCount] = shadows.cascades;

    const gp::UInt32 iblAtlasSize = kIBLQuadrantSize * 2u;
    const RDGTextureHandle skyIBL = builder.createTexture(
        "SkyIBL",
        makeTargetDesc("SkyIBL", iblAtlasSize, iblAtlasSize, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );

    const gp::UInt32 gridElementCount = getTileCount(width) * getTileCount(height) * kMaxLightsPerTile;
    const RDGBufferHandle lightGrid = builder.createBuffer(
        "LightGrid",
        gp::rhi::resource::BufferCreateDesc::create(
            "LightGrid",
            gridElementCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );

    const RDGTextureHandle ssaoRaw = builder.createTexture(
        "SSAORaw", makeTargetDesc("SSAORaw", width, height, gp::rhi::PixelFormat::R8_UNorm, kStorage)
    );
    const RDGTextureHandle ssaoBlurred = builder.createTexture(
        "SSAOBlurred", makeTargetDesc("SSAOBlurred", width, height, gp::rhi::PixelFormat::R8_UNorm, kStorage)
    );

    const RDGTextureHandle sceneColorHDR = builder.createTexture(
        "SceneColorHDR",
        makeTargetDesc("SceneColorHDR", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );

    // Wave 0: SkyIBL (Async).
    static_cast<void>(builder.addPass<SkyIBLPassData>(
        "SkyIBL",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, skyIBL, &settings](
            RDGPassBuilder& passBuilder, SkyIBLPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.writeTexture(skyIBL, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_skyIBLPipeline;
        passData.computeShader = settings.shaders.skyIBLCS;
        passData.skyIBL = passBuilder.createUAV(skyIBL, makeTexture2DUAVDesc());
    },
        [](const RDGPassExecutionContext& ctx, const SkyIBLPassData& passData) -> void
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

        SkyIBLGlobals globals{};
        std::memcpy(globals.sunDirection, passData.view->sunDirection, sizeof(passData.view->sunDirection));
        globals.sunDirection[3] = passData.view->sunIntensity;
        globals.skyParams[0] = passData.view->ambientIntensity;
        globals.skyParams[1] = static_cast<gp::Float32>(kIBLQuadrantSize);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setUAVParameter(1u, ctx.resources.getUAV(passData.skyIBL));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        const gp::UInt32 groups = getGroupCount(kIBLQuadrantSize * 2u, 8u);
        ctx.cmdList.dispatchComputeShader(groups, groups, 1u);
    }
    ));

    // Wave 2: LightCull (Async) overlaps the G-buffer.
    static_cast<void>(builder.addPass<LightCullPassData>(
        "LightCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         &invJitteredVP,
         sceneDepth,
         lightGrid,
         gridElementCount,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, LightCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(lightGrid, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        std::memcpy(passData.inverseViewProjection, invJitteredVP, sizeof(passData.inverseViewProjection));
        passData.pipeline = renderer.m_lightCullPipeline;
        passData.computeShader = settings.shaders.lightCullCS;
        passData.sceneDepth = sceneDepth;
        passData.lightGrid = passBuilder.createUAV(
            lightGrid, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
        );
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const LightCullPassData& passData) -> void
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

        LightCullGlobals globals{};
        std::memcpy(
            globals.inverseViewProjection, passData.inverseViewProjection, sizeof(globals.inverseViewProjection)
        );
        globals.grid[0] = packLightSpheres(*passData.view, globals.lightPositionRadius);
        globals.grid[1] = getTileCount(passData.width);
        globals.grid[2] = passData.width;
        globals.grid[3] = passData.height;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        params.setUAVParameter(2u, ctx.resources.getUAV(passData.lightGrid));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getTileCount(passData.width), getTileCount(passData.height), 1u);
    }
    ));

    // 4. Wave 2-3: SSAO -> SSAOBlur (Async Compute, depth-only normal reconstruction)
    static_cast<void>(builder.addPass<SSAOPassData>(
        "SSAO",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         &jitteredVP,
         &invJitteredVP,
         sceneDepth,
         ssaoRaw,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, SSAOPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(ssaoRaw, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_ssaoPipeline;
        passData.computeShader = settings.shaders.ssaoCS;
        passData.sceneDepth = sceneDepth;
        passData.output = passBuilder.createUAV(ssaoRaw, makeTexture2DUAVDesc());
        std::memcpy(passData.globals.viewProjection, jitteredVP, sizeof(passData.globals.viewProjection));
        std::memcpy(
            passData.globals.inverseViewProjection, invJitteredVP, sizeof(passData.globals.inverseViewProjection)
        );
        passData.globals.params[0] = static_cast<gp::Float32>(width);
        passData.globals.params[1] = static_cast<gp::Float32>(height);
        passData.globals.params[2] = settings.ssaoRadius;
        passData.globals.params[3] = settings.enableSSAO ? settings.ssaoIntensity : 0.0f;
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const SSAOPassData& passData) -> void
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

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        params.setUAVParameter(2u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(passData.width, 8u), getGroupCount(passData.height, 8u), 1u);
    }
    ));

    static_cast<void>(builder.addPass<SSAOBlurPassData>(
        "SSAOBlur",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, ssaoRaw, sceneDepth, ssaoBlurred, width, height, &settings](
            RDGPassBuilder& passBuilder, SSAOBlurPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(ssaoRaw, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(ssaoBlurred, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_ssaoBlurPipeline;
        passData.computeShader = settings.shaders.ssaoBlurCS;
        passData.ssaoRaw = ssaoRaw;
        passData.sceneDepth = sceneDepth;
        passData.output = passBuilder.createUAV(ssaoBlurred, makeTexture2DUAVDesc());
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const SSAOBlurPassData& passData) -> void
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

        SSAOBlurGlobals globals{};
        globals.params[0] = static_cast<gp::Float32>(passData.width);
        globals.params[1] = static_cast<gp::Float32>(passData.height);
        globals.params[2] = 250.0f;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.ssaoRaw));
        params.setShaderTexture(2u, ctx.resources.getTexture(passData.sceneDepth));
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(passData.width, 8u), getGroupCount(passData.height, 8u), 1u);
    }
    ));

    // 5. Wave 4: Visibility Buffer Tile-Binned Indirect Compute Shading (RND-903) or Legacy DeferredLighting.
    if (useVisBufferShading)
    {
        const gp::UInt32 visTilesX = getGroupCount(width, kVisShadeTileSize);
        const gp::UInt32 visTilesY = getGroupCount(height, kVisShadeTileSize);
        const gp::UInt32 maxTilesPerBin = (visTilesX * visTilesY > 0u) ? (visTilesX * visTilesY) : 1u;
        const gp::UInt32 totalWorklistEntries = kVisShadingModelCount * maxTilesPerBin;

        const RDGBufferHandle tileIndirectArgs = builder.createBuffer(
            "VisTileIndirectArgs",
            gp::rhi::resource::BufferCreateDesc::create(
                "VisTileIndirectArgs",
                kVisTileIndirectArgsUintCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                kIndirectRW
            )
        );
        const RDGBufferHandle tileWorklists = builder.createBuffer(
            "VisTileWorklists",
            gp::rhi::resource::BufferCreateDesc::create(
                "VisTileWorklists",
                totalWorklistEntries * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                kStructuredRW
            )
        );

        static_cast<void>(builder.addPass<VisTileClearPassData>(
            "VisBufferTileClear",
            RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
            [&renderer, &passResources, shadedView, tileIndirectArgs, &settings](
                RDGPassBuilder& passBuilder, VisTileClearPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(tileIndirectArgs, ResourceAccess::UAVCompute));
            passData.resources = passResources;
            passData.view = shadedView;
            passData.pipeline = renderer.m_visTileClearPipeline;
            passData.computeShader = settings.shaders.visTileClearCS;
            passData.tileIndirectArgs = passBuilder.createUAV(
                tileIndirectArgs,
                makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kVisTileIndirectArgsUintCount)
            );
        },
            [](const RDGPassExecutionContext& ctx, const VisTileClearPassData& passData) -> void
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
            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setUAVParameter(0u, ctx.resources.getUAV(passData.tileIndirectArgs));
            ctx.cmdList.setBatchedShaderParameters(shader, params);
            ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
        }
        ));

        static_cast<void>(builder.addPass<VisTileClassifyPassData>(
            "VisBufferTileClassify",
            RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
            [&renderer,
             &passResources,
             shadedView,
             visibilityBuffer,
             &culling,
             tileIndirectArgs,
             tileWorklists,
             width,
             height,
             maxTilesPerBin,
             totalWorklistEntries,
             &settings](RDGPassBuilder& passBuilder, VisTileClassifyPassData& passData) -> void
        {
            static_cast<void>(passBuilder.readTexture(visibilityBuffer, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.visibleClusters, ResourceAccess::SRVCompute));
            if (culling.materialTable.isValid())
            {
                static_cast<void>(passBuilder.readBuffer(culling.materialTable, ResourceAccess::SRVCompute));
                passData.materialTable = passBuilder.createSRV(
                    culling.materialTable,
                    makeStructuredBufferSRVDesc(
                        static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity
                    )
                );
            }
            static_cast<void>(passBuilder.writeBuffer(tileIndirectArgs, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeBuffer(tileWorklists, ResourceAccess::UAVCompute));

            passData.resources = passResources;
            passData.view = shadedView;
            passData.pipeline = renderer.m_visTileClassifyPipeline;
            passData.computeShader = settings.shaders.visTileClassifyCS;
            passData.visibilityBuffer = visibilityBuffer;
            passData.visibleClusters = passBuilder.createSRV(
                culling.visibleClusters,
                makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
            );
            passData.tileIndirectArgs = passBuilder.createUAV(
                tileIndirectArgs,
                makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kVisTileIndirectArgsUintCount)
            );
            passData.tileWorklists = passBuilder.createUAV(
                tileWorklists,
                makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), totalWorklistEntries)
            );
            passData.width = width;
            passData.height = height;
            passData.maxTilesPerBin = maxTilesPerBin;
        },
            [](const RDGPassExecutionContext& ctx, const VisTileClassifyPassData& passData) -> void
        {
            if (passData.view == nullptr || !passData.materialTable.isValid())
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

            VisTileClassifyGlobals globals{};
            globals.params[0] = passData.width;
            globals.params[1] = passData.height;
            globals.params[2] = passData.maxTilesPerBin;
            globals.params[3] = 0u;

            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            params.setShaderTexture(1u, ctx.resources.getTexture(passData.visibilityBuffer));
            params.setShaderResourceViewParameter(2u, ctx.resources.getSRV(passData.visibleClusters));
            params.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.materialTable));
            params.setUAVParameter(4u, ctx.resources.getUAV(passData.tileIndirectArgs));
            params.setUAVParameter(5u, ctx.resources.getUAV(passData.tileWorklists));
            ctx.cmdList.setBatchedShaderParameters(shader, params);
            ctx.cmdList.dispatchComputeShader(
                getGroupCount(passData.width, kVisShadeTileSize), getGroupCount(passData.height, kVisShadeTileSize), 1u
            );
        }
        ));

        static_cast<void>(builder.addPass<VisShadePassData>(
            "VisBufferShade",
            RDGPassFlags::Compute,
            [&renderer,
             &passResources,
             shadedView,
             &jitteredVP,
             &invJitteredVP,
             &prevUnjitteredVP,
             &cascadeVP,
             &cascadeSplits,
             shadowMapSize,
             visibilityBuffer,
             gbufferA,
             gbufferB,
             gbufferC,
             linearDepth,
             velocityBuffer,
             &culling,
             tileIndirectArgs,
             tileWorklists,
             lightGrid,
             &shadowCascades,
             ssaoBlurred,
             skyIBL,
             sceneColorHDR,
             gridElementCount,
             width,
             height,
             maxTilesPerBin,
             totalWorklistEntries,
             &settings](RDGPassBuilder& passBuilder, VisShadePassData& passData) -> void
        {
            static_cast<void>(passBuilder.readTexture(visibilityBuffer, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.visibleClusters, ResourceAccess::SRVCompute));
            const RDGBufferHandle worldBuf = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
            const RDGBufferHandle prevWorldBuf = culling.getGpuScene(GpuSceneBuffer::PrevWorldFromLocal);
            const RDGBufferHandle instBuf = culling.getGpuScene(GpuSceneBuffer::InstanceData);
            if (worldBuf.isValid() && prevWorldBuf.isValid() && instBuf.isValid() && culling.materialTable.isValid())
            {
                static_cast<void>(passBuilder.readBuffer(worldBuf, ResourceAccess::SRVCompute));
                static_cast<void>(passBuilder.readBuffer(prevWorldBuf, ResourceAccess::SRVCompute));
                static_cast<void>(passBuilder.readBuffer(instBuf, ResourceAccess::SRVCompute));
                static_cast<void>(passBuilder.readBuffer(culling.materialTable, ResourceAccess::SRVCompute));
                passData.worldFromLocal = passBuilder.createSRV(
                    worldBuf,
                    makeStructuredBufferSRVDesc(
                        GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity
                    )
                );
                passData.prevWorldFromLocal = passBuilder.createSRV(
                    prevWorldBuf,
                    makeStructuredBufferSRVDesc(
                        GpuScene::getStride(GpuSceneBuffer::PrevWorldFromLocal), culling.gpuSceneCapacity
                    )
                );
                passData.instanceData = passBuilder.createSRV(
                    instBuf,
                    makeStructuredBufferSRVDesc(
                        GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity
                    )
                );
                passData.materialTable = passBuilder.createSRV(
                    culling.materialTable,
                    makeStructuredBufferSRVDesc(
                        static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity
                    )
                );
            }
            static_cast<void>(passBuilder.readBuffer(tileWorklists, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.useIndirectArgsBuffer(tileIndirectArgs));
            static_cast<void>(passBuilder.readBuffer(lightGrid, ResourceAccess::SRVCompute));
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                static_cast<void>(passBuilder.readTexture(shadowCascades[c], ResourceAccess::SRVCompute));
                passData.shadowCascades[c] = shadowCascades[c];
            }
            static_cast<void>(passBuilder.readTexture(ssaoBlurred, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readTexture(skyIBL, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.writeTexture(sceneColorHDR, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeTexture(gbufferA, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeTexture(gbufferB, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeTexture(gbufferC, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeTexture(linearDepth, ResourceAccess::UAVCompute));
            static_cast<void>(passBuilder.writeTexture(velocityBuffer, ResourceAccess::UAVCompute));

            passData.resources = passResources;
            passData.view = shadedView;
            std::memcpy(passData.viewProjection, jitteredVP, sizeof(passData.viewProjection));
            std::memcpy(passData.inverseViewProjection, invJitteredVP, sizeof(passData.inverseViewProjection));
            if (shadedView != nullptr)
            {
                std::memcpy(
                    passData.currUnjitteredViewProj, shadedView->viewProjection, sizeof(passData.currUnjitteredViewProj)
                );
            }
            std::memcpy(passData.prevUnjitteredViewProj, prevUnjitteredVP, sizeof(passData.prevUnjitteredViewProj));
            std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
            std::memcpy(passData.cascadeSplits, cascadeSplits, sizeof(passData.cascadeSplits));
            passData.shadowTexelSize = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
            passData.pipeline = renderer.m_visBufferShadePipeline;
            passData.computeShader = settings.shaders.visBufferShadeCS;
            passData.materialSampler = renderer.m_materialSampler.get();
            passData.linearClampSampler = renderer.m_clampLinearSampler.get();
            passData.visibilityBuffer = visibilityBuffer;
            passData.visibleClusters = passBuilder.createSRV(
                culling.visibleClusters,
                makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
            );
            passData.tileWorklists = passBuilder.createSRV(
                tileWorklists,
                makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), totalWorklistEntries)
            );
            passData.tileIndirectArgs = tileIndirectArgs;
            passData.lightGrid = passBuilder.createSRV(
                lightGrid, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
            );
            passData.ssao = ssaoBlurred;
            passData.skyIBL = skyIBL;
            passData.output = passBuilder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
            passData.aovBaseColor = passBuilder.createUAV(gbufferA, makeTexture2DUAVDesc());
            passData.aovWorldNormal = passBuilder.createUAV(gbufferB, makeTexture2DUAVDesc());
            passData.aovRoughnessMetallic = passBuilder.createUAV(gbufferC, makeTexture2DUAVDesc());
            passData.aovLinearDepth = passBuilder.createUAV(linearDepth, makeTexture2DUAVDesc());
            passData.aovMotionVectors = passBuilder.createUAV(velocityBuffer, makeTexture2DUAVDesc());
            passData.width = width;
            passData.height = height;
            passData.maxTilesPerBin = maxTilesPerBin;
        },
            [](const RDGPassExecutionContext& ctx, const VisShadePassData& passData) -> void
        {
            gp::rhi::pipeline::ComputePipelineState* const pipeline =
                (passData.view != nullptr) ? passData.resources.pipelines->resolveComputePipeline(passData.pipeline)
                                           : nullptr;
            gp::rhi::shader::ComputeShader* const shader =
                (pipeline != nullptr)
                    ? passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader)
                    : nullptr;
            if (shader == nullptr || !passData.worldFromLocal.isValid() || !passData.prevWorldFromLocal.isValid() ||
                !passData.instanceData.isValid() || !passData.materialTable.isValid())
            {
                ctx.cmdList.clearUAVFloat(
                    ctx.resources.getUAV(passData.output), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
                );
                return;
            }

            const ShadedView& activeView = *passData.view;
            VisShadeGlobals globals{};
            std::memcpy(globals.viewProjection, passData.viewProjection, sizeof(globals.viewProjection));
            std::memcpy(
                globals.inverseViewProjection, passData.inverseViewProjection, sizeof(globals.inverseViewProjection)
            );
            std::memcpy(
                globals.currUnjitteredViewProj, passData.currUnjitteredViewProj, sizeof(globals.currUnjitteredViewProj)
            );
            std::memcpy(
                globals.prevUnjitteredViewProj, passData.prevUnjitteredViewProj, sizeof(globals.prevUnjitteredViewProj)
            );
            std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
            std::memcpy(globals.cascadeSplits, passData.cascadeSplits, sizeof(globals.cascadeSplits));
            globals.shadowParams[0] = passData.shadowTexelSize;
            globals.shadowParams[1] = 0.015f;
            globals.shadowParams[2] = 0.0005f;
            globals.shadowParams[3] = static_cast<gp::Float32>(kIBLQuadrantSize);
            std::memcpy(globals.cameraPosition, activeView.cameraPosition, sizeof(activeView.cameraPosition));
            globals.cameraPosition[3] = activeView.ambientIntensity;
            std::memcpy(globals.sunDirection, activeView.sunDirection, sizeof(activeView.sunDirection));
            globals.sunDirection[3] = activeView.sunIntensity;
            globals.grid[0] = packLightSpheres(activeView, globals.lightPositionRadius);
            globals.grid[1] = getTileCount(passData.width);
            globals.grid[2] = passData.width;
            globals.grid[3] = passData.height;
            globals.shadeParams[1] = passData.maxTilesPerBin;
            if (activeView.resources != nullptr)
            {
                globals.geometryPool = activeView.resources->getGeometryPool().getBufferDeviceAddresses();
            }
            for (gp::UInt32 i = 0u; i < globals.grid[0]; ++i)
            {
                const ShadedPointLight& light = activeView.lights[i];
                globals.lightColorIntensity[i][0] = light.color[0];
                globals.lightColorIntensity[i][1] = light.color[1];
                globals.lightColorIntensity[i][2] = light.color[2];
                globals.lightColorIntensity[i][3] = light.intensity;
            }

            gp::rhi::resource::Buffer* const indirectArgsBuf = ctx.resources.getBuffer(passData.tileIndirectArgs);
            if (indirectArgsBuf == nullptr)
            {
                return;
            }

            ctx.cmdList.setComputePipelineState(pipeline);
            for (gp::UInt32 bin = 0u; bin < kVisShadingModelCount; ++bin)
            {
                globals.shadeParams[0] = bin;
                gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
                params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
                params.setShaderTexture(1u, ctx.resources.getTexture(passData.visibilityBuffer));
                params.setShaderResourceViewParameter(2u, ctx.resources.getSRV(passData.visibleClusters));
                params.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.worldFromLocal));
                params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.prevWorldFromLocal));
                params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.instanceData));
                params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.materialTable));
                params.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.tileWorklists));
                params.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.lightGrid));
                for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
                {
                    params.setShaderTexture(9u + c, ctx.resources.getTexture(passData.shadowCascades[c]));
                }
                params.setShaderTexture(13u, ctx.resources.getTexture(passData.ssao));
                params.setShaderTexture(14u, ctx.resources.getTexture(passData.skyIBL));
                params.setShaderSampler(15u, passData.materialSampler);
                params.setShaderSampler(16u, passData.linearClampSampler);
                params.setUAVParameter(17u, ctx.resources.getUAV(passData.output));
                params.setUAVParameter(18u, ctx.resources.getUAV(passData.aovBaseColor));
                params.setUAVParameter(19u, ctx.resources.getUAV(passData.aovWorldNormal));
                params.setUAVParameter(20u, ctx.resources.getUAV(passData.aovRoughnessMetallic));
                params.setUAVParameter(21u, ctx.resources.getUAV(passData.aovLinearDepth));
                params.setUAVParameter(22u, ctx.resources.getUAV(passData.aovMotionVectors));
                ctx.cmdList.setBatchedShaderParameters(shader, params);
                ctx.cmdList.dispatchIndirectComputeShader(
                    indirectArgsBuf, bin * 3u * static_cast<gp::UInt32>(sizeof(gp::UInt32))
                );
            }
        }
        ));
    }
    else
    {
        static_cast<void>(builder.addPass<LightingPassData>(
            "DeferredLighting",
            RDGPassFlags::Compute,
            [&renderer,
             &passResources,
             shadedView,
             &invJitteredVP,
             &cascadeVP,
             &cascadeSplits,
             shadowMapSize,
             sceneDepth,
             gbufferA,
             gbufferB,
             gbufferC,
             gbufferD,
             lightGrid,
             &shadowCascades,
             ssaoBlurred,
             skyIBL,
             sceneColorHDR,
             gridElementCount,
             width,
             height,
             &settings](RDGPassBuilder& passBuilder, LightingPassData& passData) -> void
        {
            for (const RDGTextureHandle gbuffer: { gbufferA, gbufferB, gbufferC, gbufferD, sceneDepth })
            {
                static_cast<void>(passBuilder.readTexture(gbuffer, ResourceAccess::SRVCompute));
            }
            static_cast<void>(passBuilder.readBuffer(lightGrid, ResourceAccess::SRVCompute));
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                static_cast<void>(passBuilder.readTexture(shadowCascades[c], ResourceAccess::SRVCompute));
                passData.shadowCascades[c] = shadowCascades[c];
            }
            static_cast<void>(passBuilder.readTexture(ssaoBlurred, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readTexture(skyIBL, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.writeTexture(sceneColorHDR, ResourceAccess::UAVCompute));

            passData.resources = passResources;
            passData.view = shadedView;
            std::memcpy(passData.inverseViewProjection, invJitteredVP, sizeof(passData.inverseViewProjection));
            std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
            std::memcpy(passData.cascadeSplits, cascadeSplits, sizeof(passData.cascadeSplits));
            passData.shadowTexelSize = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
            passData.pipeline = renderer.m_lightingPipeline;
            passData.computeShader = settings.shaders.lightingCS;
            passData.linearClampSampler = renderer.m_clampLinearSampler.get();
            passData.gbuffers[0] = gbufferA;
            passData.gbuffers[1] = gbufferB;
            passData.gbuffers[2] = gbufferC;
            passData.gbuffers[3] = gbufferD;
            passData.sceneDepth = sceneDepth;
            passData.lightGrid = passBuilder.createSRV(
                lightGrid, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
            );
            passData.ssao = ssaoBlurred;
            passData.skyIBL = skyIBL;
            passData.output = passBuilder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
            passData.width = width;
            passData.height = height;
        },
            [](const RDGPassExecutionContext& ctx, const LightingPassData& passData) -> void
        {
            gp::rhi::pipeline::ComputePipelineState* const pipeline =
                (passData.view != nullptr) ? passData.resources.pipelines->resolveComputePipeline(passData.pipeline)
                                           : nullptr;
            gp::rhi::shader::ComputeShader* const shader =
                (pipeline != nullptr)
                    ? passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader)
                    : nullptr;
            if (shader == nullptr)
            {
                ctx.cmdList.clearUAVFloat(
                    ctx.resources.getUAV(passData.output), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
                );
                return;
            }

            const ShadedView& activeView = *passData.view;
            LightingGlobals globals{};
            std::memcpy(
                globals.inverseViewProjection, passData.inverseViewProjection, sizeof(globals.inverseViewProjection)
            );
            std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
            std::memcpy(globals.cascadeSplits, passData.cascadeSplits, sizeof(globals.cascadeSplits));
            globals.shadowParams[0] = passData.shadowTexelSize;
            globals.shadowParams[1] = 0.015f;
            globals.shadowParams[2] = 0.0005f;
            globals.shadowParams[3] = static_cast<gp::Float32>(kIBLQuadrantSize);
            std::memcpy(globals.cameraPosition, activeView.cameraPosition, sizeof(activeView.cameraPosition));
            globals.cameraPosition[3] = activeView.ambientIntensity;
            std::memcpy(globals.sunDirection, activeView.sunDirection, sizeof(activeView.sunDirection));
            globals.sunDirection[3] = activeView.sunIntensity;
            globals.grid[0] = packLightSpheres(activeView, globals.lightPositionRadius);
            globals.grid[1] = getTileCount(passData.width);
            globals.grid[2] = passData.width;
            globals.grid[3] = passData.height;
            for (gp::UInt32 i = 0u; i < globals.grid[0]; ++i)
            {
                const ShadedPointLight& light = activeView.lights[i];
                globals.lightColorIntensity[i][0] = light.color[0];
                globals.lightColorIntensity[i][1] = light.color[1];
                globals.lightColorIntensity[i][2] = light.color[2];
                globals.lightColorIntensity[i][3] = light.intensity;
            }

            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            for (gp::UInt32 i = 0u; i < 4u; ++i)
            {
                params.setShaderTexture(1u + i, ctx.resources.getTexture(passData.gbuffers[i]));
            }
            params.setShaderTexture(5u, ctx.resources.getTexture(passData.sceneDepth));
            params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.lightGrid));
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                params.setShaderTexture(7u + c, ctx.resources.getTexture(passData.shadowCascades[c]));
            }
            params.setShaderTexture(11u, ctx.resources.getTexture(passData.ssao));
            params.setShaderTexture(12u, ctx.resources.getTexture(passData.skyIBL));
            params.setShaderSampler(13u, passData.linearClampSampler);
            params.setUAVParameter(14u, ctx.resources.getUAV(passData.output));
            ctx.cmdList.setBatchedShaderParameters(shader, params);
            ctx.cmdList.dispatchComputeShader(getTileCount(passData.width), getTileCount(passData.height), 1u);
        }
        ));
    }

    LightingData& lighting = builder.getBlackboard().create<LightingData>();
    lighting.sceneColorHDR = sceneColorHDR;
    lighting.ssao = ssaoBlurred;
    lighting.skyIBL = skyIBL;
    lighting.lightGrid = lightGrid;
    lighting.lightGridElementCount = gridElementCount;
}

}   // namespace gp::renderer
