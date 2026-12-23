// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file LightingPasses.cpp
/// @brief Lighting stage: atmosphere tables + sky capture, tiled light culling, SSAO + bilateral blur (all async
/// compute),
///        then the deferred PBR resolve that joins them. Publishes `LightingData`.
/// @details Reads only blackboard contracts: the G-buffer and depth (`SceneTextures`), the cascades (`ShadowData`), and
///          the camera / cascade matrices (`DeferredViewData`).

#include "atmosphere/AtmospherePasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "deferred/ClearingComputePass.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "gi/DynamicGiStage.hpp"
#include "gi/probes/ScreenProbeGather.hpp"
#include "lighting/lightgrid/LightGridPasses.hpp"
#include "lighting/LightTree.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/Memory.hpp"
#include "pathtracing/PathTracer.hpp"
#include "pathtracing/PathTracerDenoiser.hpp"   // IWYU pragma: keep
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterBinder.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shaders/ShaderParameters.hpp"   // IWYU pragma: keep
#include "shadows/vsm/VsmPageMarkingInternal.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "shadows/vsm/VsmProjection.hpp"
#include "visbuffer/shading/ShadingBinPasses.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <bit>

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `DeferredLighting.hlsl`.
struct LightingGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 cascadeSplits[4];
    gp::Float32 shadowParams[4];
    gp::Float32 cameraPosition[4];
    gp::UInt32 targetSize[4];
    LightGridParams lightGrid;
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
    gp::UInt32 targetSize[4];
    gp::UInt32 shadeParams[4];
    GeometryPoolAddresses geometryPool{};
    LightGridParams lightGrid;
};

/// @brief `$Globals` of `DeferredPathTrace.hlsl`.
struct LivePathTraceGlobals
{
    gp::Float32 invViewProj[16];
    gp::Float32 cameraPosition[4];
    gp::Float32 sunDirection[4];
    gp::UInt32 viewportAndFrame[4];
    gp::UInt32 pathParams[4];
    gp::UInt32 lightParams[4];
    gp::Float32 rayParams[4];
    PathTracerGeometryBda geometryPool;
    rendercore::AtmosphereViewParams atmosphere;
};

static_assert(DeferredRenderer::kShadowCascadeCount == 4u, "The lighting shaders declare four cascade textures.");

/// @brief Shader parameters of `VisBufferTileClassify.hlsl` `clearCS`.
GP_BEGIN_SHADER_PARAMS(VisTileClearParams)
GP_UAV_BUFFER(gTileIndirectArgs)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `VisBufferTileClassify.hlsl` `mainCS`.
GP_BEGIN_SHADER_PARAMS(VisTileClassifyParams)
GP_CONSTANTS(VisTileClassifyGlobals, globals)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gMaterialTable)
GP_UAV_BUFFER(gTileIndirectArgs)
GP_UAV_BUFFER(gTileWorklists)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `VisBufferShade.hlsl`.
GP_BEGIN_SHADER_PARAMS(VisShadeParams)
GP_CONSTANTS(VisShadeGlobals, globals)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gInstancePayload)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gMaterialTable)
GP_SRV_BUFFER(gTileWorklists)
GP_SRV_BUFFER(gLightGridCells)
GP_TEXTURE(gShadowCascade0)
GP_TEXTURE(gShadowCascade1)
GP_TEXTURE(gShadowCascade2)
GP_TEXTURE(gShadowCascade3)
GP_TEXTURE(gSSAO)
GP_TEXTURE(gSkyIBL)
GP_SAMPLER(gMaterialSampler)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gSceneColor)
GP_UAV_TEXTURE(gAovBaseColor)
GP_UAV_TEXTURE(gAovWorldNormal)
GP_UAV_TEXTURE(gAovRoughnessMetallic)
GP_UAV_TEXTURE(gAovLinearDepth)
GP_UAV_TEXTURE(gAovMotionVectors)
GP_UAV_TEXTURE(gAovEmissive)
GP_SRV_BUFFER(gGeometryPagePool)
GP_SRV_BUFFER(gClusterPageFixups)
GP_SRV_BUFFER(gPageResidencyTable)
GP_SRV_BUFFER(gLightGridIndices)
GP_SRV_BUFFER(gLights)
GP_TEXTURE(gVsmShadowMask)
GP_TEXTURE(gEnergyLut)
GP_UAV_TEXTURE(gAovMaterial)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `DeferredLighting.hlsl`.
GP_BEGIN_SHADER_PARAMS(DeferredLightingParams)
GP_CONSTANTS(LightingGlobals, globals)
GP_TEXTURE(gGBufferA)
GP_TEXTURE(gGBufferB)
GP_TEXTURE(gGBufferC)
GP_TEXTURE(gGBufferD)
GP_TEXTURE(gSceneDepth)
GP_SRV_BUFFER(gLightGridCells)
GP_TEXTURE(gShadowCascade0)
GP_TEXTURE(gShadowCascade1)
GP_TEXTURE(gShadowCascade2)
GP_TEXTURE(gShadowCascade3)
GP_TEXTURE(gSSAO)
GP_TEXTURE(gSkyIBL)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gSceneColor)
GP_SRV_BUFFER(gLightGridIndices)
GP_SRV_BUFFER(gLights)
GP_TEXTURE(gVsmShadowMask)
GP_TEXTURE(gEnergyLut)
GP_SRV_BUFFER(gMaterialTable)
GP_TEXTURE(gAovMaterial)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `VsmProjection.hlsl`.
GP_BEGIN_SHADER_PARAMS(VsmProjectionShaderParams)
GP_CONSTANTS(VsmProjectionParams, globals)
GP_SRV_TEXTURE(gSceneDepth)
GP_SRV_BUFFER(gVsmProjections)
GP_SRV_BUFFER(gVsmPageTable)
GP_SRV_TEXTURE(gPhysicalPagePool)
GP_UAV_TEXTURE(gOutShadowMask)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `DeferredPathTrace.hlsl`.
GP_BEGIN_SHADER_PARAMS(LivePathTraceParams)
GP_CONSTANTS(LivePathTraceGlobals, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gGBufferA)
GP_TEXTURE(gGBufferB)
GP_TEXTURE(gGBufferC)
GP_TEXTURE(gVelocity)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gPrevHistory)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gMaterialTable)
GP_SRV_BUFFER(gAnalyticLights)
GP_SRV_BUFFER(gAliasTable)
GP_UAV_TEXTURE(gOutSceneColorHDR)
GP_UAV_TEXTURE(gOutHistory)
GP_TEXTURE(gPrimaryEmissive)
GP_TEXTURE(gEnergyLut)
GP_TEXTURE(gAovMaterial)
GP_SAMPLER(gMaterialSampler)
GP_SRV_BUFFER(gMaterialParameters)   // Material switch build only.
GP_SRV_BUFFER(gRasterLights)
GP_TEXTURE(gAtmosphereTransmittance)
GP_TEXTURE(gAtmosphereSkyView)
GP_END_SHADER_PARAMS()

/// @brief FNV-1a offset basis: the value a hash chain starts from.
constexpr gp::UInt64 kHashSeed = 14695981039346656037ULL;

/// @brief Extends an FNV-1a hash over raw bytes.
/// @param[in] hash Hash so far, or `kHashSeed`.
/// @param[in] data Bytes to add; may be null when `byteCount` is 0.
/// @param[in] byteCount Number of bytes.
/// @return Extended hash.
[[nodiscard]] gp::UInt64 hashBytes(gp::UInt64 hash, const void* const data, const gp::USize byteCount) noexcept
{
    const gp::UInt8* const bytes = static_cast<const gp::UInt8*>(data);
    for (gp::USize i = 0u; i < byteCount; ++i)
    {
        hash ^= static_cast<gp::UInt64>(bytes[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

/// @brief Arena payload of the Visibility Buffer shading pass.
struct VisShadePassData
{
    /// @brief Parameters shared by every bin; each dispatch patches `globals.shadeParams[0]`.
    VisShadeParams params{};

    /// @brief Shader and pipeline to dispatch.
    gp::rdg::RDGComputeShader shader{};

    /// @brief Per-bin indirect dispatch arguments written by the tile classification.
    RDGBufferHandle tileIndirectArgs{};

    /// @brief False when a view or a scene input is missing: the pass clears the scene color instead.
    bool canShade{ false };
};

/// @brief Adds the tile/material-binned Visibility Buffer shading: one indirect dispatch per shading-model bin.
/// @details `gp::rdg::addComputePass()` dispatches a fixed grid once; this pass dispatches every bin from its own
///          indirect arguments, rebinding only the bin index. When it cannot shade it clears the scene color, which
///          every later pass reads.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] params Shader parameters.
/// @param[in] shader Compute shader reference.
/// @param[in] tileIndirectArgs Indirect arguments of the bins.
/// @param[in] canShade True when the view and every scene input exist.
/// @param[in] hasPageStreaming True when the three page-streaming views are bound.
void addVisBufferShadePass(
    gp::rdg::RDGBuilder& builder,
    const VisShadeParams& params,
    const gp::rdg::RDGComputeShader& shader,
    const RDGBufferHandle tileIndirectArgs,
    const bool canShade,
    const bool hasPageStreaming
) noexcept
{
    const gp::rdg::RDGShaderBindingTable* const bindings = gp::rdg::detail::findComputeBindings(shader);
    // Unshaded frames only clear, and frames without page streaming leave its three views unbound, as they always were.
    const gp::rdg::RDGNullParameterPolicy nullPolicy = (canShade && hasPageStreaming)
                                                           ? gp::rdg::RDGNullParameterPolicy::Reject
                                                           : gp::rdg::RDGNullParameterPolicy::Skip;
    static_cast<void>(builder.addPass<VisShadePassData>(
        "VisBufferShade",
        RDGPassFlags::Compute,
        [&params, &shader, tileIndirectArgs, canShade, bindings, nullPolicy](
            RDGPassBuilder& passBuilder, VisShadePassData& passData
        ) -> void
    {
        passData.params = params;
        passData.shader = shader;
        passData.tileIndirectArgs = tileIndirectArgs;
        passData.canShade = canShade;
        static_cast<void>(passBuilder.useIndirectArgsBuffer(tileIndirectArgs));
        static_cast<void>(passBuilder.declareShaderParameters(params, bindings, nullPolicy));
    },
        [](const RDGPassExecutionContext& ctx, const VisShadePassData& passData) -> void
    {
        const gp::rdg::RDGComputeShader& shader = passData.shader;
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.canShade ? shader.pipelines->resolveComputePipeline(shader.pipeline) : nullptr;
        gp::rhi::shader::ComputeShader* const computeShader =
            (pipeline != nullptr) ? shader.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(shader.shader)
                                  : nullptr;
        const gp::rdg::RDGShaderBindingTable* const bindings =
            (computeShader != nullptr) ? shader.shaders->getBindingTable(shader.shader) : nullptr;
        if (bindings == nullptr)
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(passData.params.gSceneColor),
                gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
            );
            return;
        }
        gp::rhi::resource::Buffer* const indirectArgs = ctx.resources.getBuffer(passData.tileIndirectArgs);
        if (indirectArgs == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        VisShadeParams binParams = passData.params;
        for (gp::UInt32 bin = 0u; bin < kVisShadingModelCount; ++bin)
        {
            binParams.globals.shadeParams[0] = bin;
            gp::rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
            static_cast<void>(gp::rdg::bindShaderParameters(ctx.resources, *bindings, binParams, batched));
            ctx.cmdList.setBatchedShaderParameters(computeShader, batched);
            ctx.cmdList.dispatchIndirectComputeShader(
                indirectArgs, bin * 3u * static_cast<gp::UInt32>(sizeof(gp::UInt32))
            );
        }
    }
    ));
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
    GP_RDG_EVENT_SCOPE(builder, "Lighting");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const math::Matrix4x4F& jitteredVP = viewData.jitteredViewProj;
    const math::Matrix4x4F& invJitteredVP = viewData.invJitteredViewProj;
    const math::Matrix4x4F& prevUnjitteredVP = viewData.prevUnjitteredViewProj;
    const math::Matrix4x4F(&cascadeVP)[kShadowCascadeCount] = viewData.cascadeViewProj;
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

    // P4.2 + P4.6: Screen-space Virtual Shadow Map page marking and SMRT contact-hardening projection.
    RDGTextureHandle vsmShadowMask{};
    bool useVsmShadowMask = false;
    if (VsmFrameData* const vsmFrame = builder.getBlackboard().tryGet<VsmFrameData>();
        vsmFrame != nullptr && vsmFrame->isEnabled && renderer.m_vsmPagePool && renderer.m_vsmPagePool->isValid())
    {
        VsmMarkFeedback completedFeedback{};
        while (renderer.m_vsmMarkStatsReadback.tryRead(builder.getFrameIndex(), completedFeedback))
        {
            renderer.m_lastVsmMarkFeedback = completedFeedback;
        }
        renderer.m_vsmPoolStats.markedPagesThisFrame = renderer.m_lastVsmMarkFeedback.stats.uniquePagesMarked;
        addVsmPageMarkingPasses(
            builder,
            renderer.m_vsmClearRequestedPipeline,
            renderer.m_vsmMarkPagesPipeline,
            viewData,
            *renderer.m_vsmPagePool,
            sceneDepth,
            renderer.m_vsmLevelBias,
            *vsmFrame,
            renderer.m_vsmMarkStatsReadback
        );

        if (vsmFrame->projections.isValid() && vsmFrame->pageTable.isValid() && vsmFrame->physicalPagePool.isValid() &&
            shadedView != nullptr && renderer.m_vsmProjectPipeline.isValid() && settings.shaders.vsmProjectCS.isValid())
        {
            vsmShadowMask = builder.createTexture(
                "VsmShadowMask",
                makeTargetDesc("VsmShadowMask", width, height, gp::rhi::PixelFormat::R16_Float, kStorage)
            );
            const gp::UInt32 clipmapCount =
                gp::math::min(vsmFrame->activeVirtualMapCount, DeferredRenderer::kVsmClipmapCount);
            const gp::UInt32 maxPageEntries = renderer.m_vsmPagePool->getStats().maxVirtualMaps * kVsmPagesPerMap;
            const math::Vector3F sunDir{ shadedView->sunDirection[0],
                                         shadedView->sunDirection[1],
                                         shadedView->sunDirection[2] };
            VsmSmrtSettings smrt{};
            // Scale SMRT march delta and bias to the directional clipmap Z span (`8 * baseHalfExtent`) so low
            // ground-contact occluders (wheels, bollards, kickstands) are never skipped by step 0.
            smrt.rayMaxDepthDelta = 0.004f;
            smrt.depthBias = 0.00025f;
            VsmProjectionShaderParams projParams{};
            projParams.globals = makeVsmProjectionParams(
                invJitteredVP,
                sunDir,
                0.0008f,
                smrt,
                width,
                height,
                0u,
                vsmFrame->atlasPagesX,
                vsmFrame->arraySliceCount,
                static_cast<gp::UInt32>(builder.getFrameIndex())
            );
            projParams.globals.poolParams[3] = clipmapCount;
            const bool useShadowRays =
                renderer.m_vsmProjectHwrtPipeline.isValid() && renderer.m_rayTracingSceneExtension.isTlasReady();
            if (useShadowRays)
            {
                projParams.globals.rayParams[0] = renderer.m_rayTracingSceneExtension.getTlasBindlessIndex();
            }
            projParams.gSceneDepth = builder.createSRV(
                sceneDepth,
                gp::rhi::view::ViewDesc::createTextureSRV()
                    .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
                    .asViewDesc()
            );
            projParams.gVsmProjections = builder.createSRV(
                vsmFrame->projections,
                makeStructuredBufferSRVDesc(sizeof(VsmProjectionData), vsmFrame->activeVirtualMapCount)
            );
            projParams.gVsmPageTable =
                builder.createSRV(vsmFrame->pageTable, makeStructuredBufferSRVDesc(sizeof(gp::UInt32), maxPageEntries));
            projParams.gPhysicalPagePool = builder.createSRV(
                vsmFrame->physicalPagePool,
                gp::rhi::view::ViewDesc::createTextureSRV()
                    .setDimension(gp::rhi::resource::TextureDimension::Texture2DArray)
                    .setArrayRange(0u, static_cast<gp::UInt16>(vsmFrame->arraySliceCount))
                    .asViewDesc()
            );
            projParams.gOutShadowMask = builder.createUAV(vsmShadowMask, makeTexture2DUAVDesc());

            static_cast<void>(gp::rdg::addComputePass(
                builder,
                "VsmProjection",
                projParams,
                gp::rdg::RDGComputeShader{
                  passResources.shaders,
                  passResources.pipelines,
                  useShadowRays ? settings.shaders.vsmProjectHwrtCS : settings.shaders.vsmProjectCS,
                  useShadowRays ? renderer.m_vsmProjectHwrtPipeline : renderer.m_vsmProjectPipeline },
                gp::rdg::RDGGroupCount{ getGroupCount(width, 8u), getGroupCount(height, 8u), 1u }
            ));

            vsmFrame->shadowMask = vsmShadowMask;
            useVsmShadowMask = settings.enableShadows;
        }
    }

    // Wave 0-3: raster light upload + froxel light grid (async, independent of depth).
    LightGridShaders gridShaders{};
    gridShaders.countPipeline = renderer.m_lightGridCountPipeline;
    gridShaders.prefixSumPipeline = renderer.m_lightGridPrefixSumPipeline;
    gridShaders.scatterPipeline = renderer.m_lightGridScatterPipeline;
    gridShaders.countShader = settings.shaders.lightGridCountCS;
    gridShaders.prefixSumShader = settings.shaders.lightGridPrefixSumCS;
    gridShaders.scatterShader = settings.shaders.lightGridScatterCS;
    LightGridViewInputs gridInputs{};
    gridInputs.view = shadedView;
    gridInputs.viewProjection = jitteredVP;
    gridInputs.inverseViewProjection = invJitteredVP;
    gridInputs.width = width;
    gridInputs.height = height;
    const LightGridData lightGrid =
        addLightGridPasses(builder, gridShaders, passResources, gridInputs, renderer.m_rasterLightStaging);

    const RDGTextureHandle sceneColorHDR = builder.createTexture(
        "SceneColorHDR",
        makeTargetDesc("SceneColorHDR", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );

    // Every pass below dispatches nothing without a view, but still declares its edges for the passes that read it.
    const bool hasView = shadedView != nullptr;

    // Wave 0: atmosphere tables and sky capture (async).
    const auto makeAtmosphereShader = [&renderer, &passResources](
                                          const ShaderAssetHandle shader, const gp::USize pipelineIndex
                                      ) -> gp::rdg::RDGComputeShader
    {
        return gp::rdg::RDGComputeShader{
            passResources.shaders, passResources.pipelines, shader, renderer.m_atmospherePipelines[pipelineIndex]
        };
    };
    AtmosphereShaders atmosphereShaders{};
    atmosphereShaders.transmittance = makeAtmosphereShader(settings.shaders.atmosphereTransmittanceCS, 0u);
    atmosphereShaders.multiScattering = makeAtmosphereShader(settings.shaders.atmosphereMultiScatteringCS, 1u);
    atmosphereShaders.distantSkyLight = makeAtmosphereShader(settings.shaders.atmosphereDistantSkyLightCS, 2u);
    atmosphereShaders.skyView = makeAtmosphereShader(settings.shaders.atmosphereSkyViewCS, 3u);
    atmosphereShaders.aerialBuild = makeAtmosphereShader(settings.shaders.atmosphereAerialBuildCS, 4u);
    atmosphereShaders.aerialApply = makeAtmosphereShader(settings.shaders.atmosphereAerialApplyCS, 5u);
    atmosphereShaders.skyCapture = makeAtmosphereShader(settings.shaders.atmosphereSkyCaptureCS, 6u);
    AtmosphereInputs atmosphereInputs{};
    atmosphereInputs.sky = viewData.sky;
    atmosphereInputs.invViewProj = invJitteredVP;
    atmosphereInputs.linearClampSampler = renderer.m_clampLinearSampler.get();
    atmosphereInputs.hasView = hasView;
    atmosphereInputs.preExposure = viewData.preExposure;
    if (hasView)
    {
        gp::memory::copyMemory(
            atmosphereInputs.cameraPosition, shadedView->cameraPosition, sizeof(atmosphereInputs.cameraPosition)
        );
    }
    AtmosphereFrameData& atmosphere = builder.getBlackboard().create<AtmosphereFrameData>();
    atmosphere = addAtmospherePasses(builder, renderer.m_atmosphere, atmosphereShaders, atmosphereInputs);
    const RDGTextureHandle skyIBL = atmosphere.skyCapture;
    if (atmosphere.hasTables())
    {
        // Global illumination takes the sky as constants, so it lights with the sky of a few frames ago.
        if (!renderer.m_distantSkyReadback.isValid())
        {
            static_cast<void>(renderer.m_distantSkyReadback.initialize(gp::Name("AtmosphereDistantSkyReadback")));
        }
        if (renderer.m_distantSkyReadback.isValid())
        {
            static_cast<void>(
                renderer.m_distantSkyReadback.tryRead(builder.getFrameIndex(), renderer.m_distantSkyLight)
            );
            static_cast<void>(renderer.m_distantSkyReadback.enqueue(builder, atmosphere.distantSkyLight));
        }
    }

    // 4. Wave 2: Short-range screen-space bent-normal AO (P6.1, replaces SSAO + SSAOBlur).
    BentNormalAoInputs aoInputs{};
    aoInputs.sceneDepth = sceneDepth;
    aoInputs.viewProj = jitteredVP;
    aoInputs.invViewProj = invJitteredVP;
    aoInputs.width = width;
    aoInputs.height = height;
    aoInputs.radius = settings.ssaoRadius;
    aoInputs.intensity = settings.enableSSAO ? settings.ssaoIntensity : 0.0f;
    aoInputs.dispatchWork = hasView;
    aoInputs.shader = gp::rdg::RDGComputeShader{
        passResources.shaders, passResources.pipelines, settings.shaders.bentNormalAoCS, renderer.m_bentNormalAoPipeline
    };
    const RDGTextureHandle ssaoBlurred = addBentNormalAoPass(builder, aoInputs);

    // Emission of the first visible surface, for the path tracer: GBufferD, or an AOV the Visibility Buffer shading
    // writes (its lit color already holds the emission, so nothing else could recover it).
    const RDGTextureHandle primaryEmissive =
        useVisBufferShading
            ? builder.createTexture(
                  "VisAovEmissive",
                  makeTargetDesc("VisAovEmissive", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
              )
            : gbufferD;

    // 5. Wave 4: Per-Material Shading Bins (P3.6) or Legacy 4-Bin Tile Classify + Shade / DeferredLighting.
    const bool usePerMaterialShadingBins = useVisBufferShading && settings.shaders.shadingBinCountCS.isValid() &&
                                           settings.shaders.shadingBinReserveCS.isValid() &&
                                           settings.shaders.shadingBinScatterCS.isValid() &&
                                           settings.shaders.visBufferShadeBinCS.isValid();
    // `uTargetSize.z` of the shading shaders. Bit 0: read the VSM shadow mask, bit 1: GI brings the sky light.
    const gp::UInt32 shadeFlags = (useVsmShadowMask ? 1u : 0u) | (replacesSkyLight(builder) ? 2u : 0u);
    if (usePerMaterialShadingBins)
    {
        // Re-initialize the background PSO cache if the shader was hot-reloaded.
        gp::rhi::shader::ComputeShader* const activeShadeShader =
            (passResources.shaders != nullptr) ? passResources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(
                                                     settings.shaders.visBufferShadeBinCS
                                                 )
                                               : nullptr;
        if (activeShadeShader != nullptr && renderer.m_shadingBinPipelines.getShader() != activeShadeShader)
        {
            static_cast<void>(renderer.m_shadingBinPipelines.initialize(activeShadeShader));
        }

        VisBufferShadingBinInputs binInputs{};
        binInputs.width = width;
        binInputs.height = height;
        binInputs.shadowMapSize = shadowMapSize;
        binInputs.hasView = hasView;
        binInputs.preExposure = viewData.preExposure;
        binInputs.enableShadows = settings.enableShadows;
        binInputs.shadedView = shadedView;
        binInputs.settings = &settings;
        binInputs.passResources = &passResources;
        binInputs.culling = &culling;
        binInputs.lightGrid = &lightGrid;
        binInputs.gpuScene = renderer.m_gpuScene.get();
        binInputs.pipelineCache = &renderer.m_shadingBinPipelines;
        binInputs.countPipeline = renderer.m_shadingBinCountPipeline;
        binInputs.reservePipeline = renderer.m_shadingBinReservePipeline;
        binInputs.scatterPipeline = renderer.m_shadingBinScatterPipeline;
        binInputs.materialSampler = renderer.m_materialSampler.get();
        binInputs.linearClampSampler = renderer.m_clampLinearSampler.get();
        binInputs.jitteredVP = jitteredVP;
        binInputs.invJitteredVP = invJitteredVP;
        binInputs.prevUnjitteredVP = prevUnjitteredVP;
        for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
        {
            binInputs.cascadeVP[c] = cascadeVP[c];
            binInputs.cascadeSplits[c] = cascadeSplits[c];
            binInputs.shadowCascades[c] = shadowCascades[c];
        }
        binInputs.visibilityBuffer = visibilityBuffer;
        binInputs.vsmShadowMask = vsmShadowMask;
        binInputs.shadeFlags = shadeFlags;
        binInputs.ssaoBlurred = ssaoBlurred;
        binInputs.skyIBL = skyIBL;
        binInputs.energyLut = viewData.energyLut;
        binInputs.sceneColorHDR = sceneColorHDR;
        binInputs.gbufferA = gbufferA;
        binInputs.gbufferB = gbufferB;
        binInputs.gbufferC = gbufferC;
        binInputs.linearDepth = linearDepth;
        binInputs.velocityBuffer = velocityBuffer;
        binInputs.primaryEmissive = primaryEmissive;
        binInputs.materialAov = sceneTextures.materialAov;
        addVisBufferShadingBinPasses(builder, binInputs);
    }
    else if (useVisBufferShading)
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

        const RDGUAVHandle tileIndirectArgsUAV = builder.createUAV(
            tileIndirectArgs,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kVisTileIndirectArgsUintCount)
        );
        const RDGSRVHandle visibleClusters = builder.createSRV(
            culling.visibleClusters,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
            )
        );
        const RDGSRVHandle materialTable =
            culling.materialTable.isValid()
                ? builder.createSRV(
                      culling.materialTable,
                      makeStructuredBufferSRVDesc(
                          static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity
                      )
                  )
                : RDGSRVHandle{};

        VisTileClearParams clearParams{};
        clearParams.gTileIndirectArgs = tileIndirectArgsUAV;
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "VisBufferTileClear",
            clearParams,
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                       passResources.pipelines,
                                       settings.shaders.visTileClearCS,
                                       renderer.m_visTileClearPipeline },
            gp::rdg::RDGGroupCount{ hasView ? 1u : 0u, 1u, 1u },
            RDGPassFlags::AsyncCompute
        ));

        VisTileClassifyParams classifyParams{};
        classifyParams.globals.params[0] = width;
        classifyParams.globals.params[1] = height;
        classifyParams.globals.params[2] = maxTilesPerBin;
        classifyParams.gVisibilityBuffer = visibilityBuffer;
        classifyParams.gVisibleClusters = visibleClusters;
        classifyParams.gMaterialTable = materialTable;
        classifyParams.gTileIndirectArgs = tileIndirectArgsUAV;
        classifyParams.gTileWorklists = builder.createUAV(
            tileWorklists,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), totalWorklistEntries)
        );
        const bool canClassify = hasView && materialTable.isValid();
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "VisBufferTileClassify",
            classifyParams,
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                       passResources.pipelines,
                                       settings.shaders.visTileClassifyCS,
                                       renderer.m_visTileClassifyPipeline },
            gp::rdg::RDGGroupCount{ canClassify ? visTilesX : 0u, visTilesY, 1u },
            RDGPassFlags::AsyncCompute
        ));

        VisShadeParams shade{};
        VisShadeGlobals& shadeGlobals = shade.globals;
        rendercore::toGpuColumnMajor(jitteredVP, shadeGlobals.viewProjection);
        rendercore::toGpuColumnMajor(invJitteredVP, shadeGlobals.inverseViewProjection);
        rendercore::toGpuColumnMajor(prevUnjitteredVP, shadeGlobals.prevUnjitteredViewProj);
        rendercore::toGpuColumnMajor(cascadeVP, shadeGlobals.cascadeViewProj);
        gp::memory::copyMemory(shadeGlobals.cascadeSplits, cascadeSplits, sizeof(shadeGlobals.cascadeSplits));
        shadeGlobals.shadowParams[0] = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
        shadeGlobals.shadowParams[1] = 0.015f;
        shadeGlobals.shadowParams[2] = 0.0005f;
        shadeGlobals.shadowParams[3] = static_cast<gp::Float32>(kSkyCaptureQuadrantSize);
        shadeGlobals.targetSize[0] = width;
        shadeGlobals.targetSize[1] = height;
        shadeGlobals.targetSize[2] = shadeFlags;
        shadeGlobals.shadeParams[1] = maxTilesPerBin;
        shadeGlobals.shadeParams[2] = culling.gpuSceneFrame;
        shadeGlobals.shadeParams[3] = std::bit_cast<gp::UInt32>(viewData.preExposure);
        shadeGlobals.lightGrid = lightGrid.params;
        // When P6.5 stochastic shadowed many-lights owns direct local lighting, suppress unshadowed LightGrid locals
        // so point/spot lights are not double-counted (directional sun remains evaluated here).
        const bool stochasticOwnsLocalLights =
            requiresGiSceneState(viewData.giMethod) && settings.enableStochasticManyLights &&
            (settings.stochasticManyLightsBlend >= 0.5f) && settings.shaders.stochasticLightsSampleCS.isValid() &&
            settings.shaders.stochasticLightsTraceCS.isValid() && settings.shaders.stochasticLightsDenoiseCS.isValid();
        if (stochasticOwnsLocalLights)
        {
            shadeGlobals.lightGrid.lights[0] = 0u;
            shadeGlobals.lightGrid.lights[1] = 0u;
        }
        if (hasView)
        {
            rendercore::toGpuColumnMajor(shadedView->viewProjection, shadeGlobals.currUnjitteredViewProj);
            gp::memory::copyMemory(
                shadeGlobals.cameraPosition, shadedView->cameraPosition, sizeof(shadedView->cameraPosition)
            );
            shadeGlobals.cameraPosition[3] = shadedView->ambientIntensity;
            if (shadedView->resources != nullptr)
            {
                shadeGlobals.geometryPool = shadedView->resources->getGeometryPool().getBufferDeviceAddresses();
            }
        }
        shade.gVisibilityBuffer = visibilityBuffer;
        shade.gVisibleClusters = visibleClusters;
        const RDGBufferHandle worldBuf = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
        const RDGBufferHandle payloadBuf = culling.instancePayload;
        const RDGBufferHandle instBuf = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        const bool hasSceneInputs =
            worldBuf.isValid() && payloadBuf.isValid() && instBuf.isValid() && materialTable.isValid();
        if (hasSceneInputs)
        {
            shade.gWorldFromLocal = builder.createSRV(
                worldBuf,
                makeStructuredBufferSRVDesc(
                    GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity
                )
            );
            shade.gInstancePayload = builder.createSRV(
                payloadBuf,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(GpuSceneInstancePayloadElement)), culling.instancePayloadCapacity
                )
            );
            shade.gInstanceData = builder.createSRV(
                instBuf,
                makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
            );
            shade.gMaterialTable = materialTable;
        }
        shade.gTileWorklists = builder.createSRV(
            tileWorklists,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), totalWorklistEntries)
        );
        const LightGridShaderViews shadeGrid = createLightGridViews(builder, lightGrid);
        shade.gLightGridCells = shadeGrid.cells;
        shade.gLightGridIndices = shadeGrid.indices;
        shade.gLights = shadeGrid.lights;
        shade.gShadowCascade0 = shadowCascades[0];
        shade.gShadowCascade1 = shadowCascades[1];
        shade.gShadowCascade2 = shadowCascades[2];
        shade.gShadowCascade3 = shadowCascades[3];
        shade.gVsmShadowMask = vsmShadowMask.isValid() ? vsmShadowMask : shadowCascades[0];
        shade.gSSAO = ssaoBlurred;
        shade.gSkyIBL = skyIBL;
        shade.gEnergyLut = viewData.energyLut;
        shade.gMaterialSampler = renderer.m_materialSampler.get();
        shade.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        shade.gSceneColor = builder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
        shade.gAovBaseColor = builder.createUAV(gbufferA, makeTexture2DUAVDesc());
        shade.gAovWorldNormal = builder.createUAV(gbufferB, makeTexture2DUAVDesc());
        shade.gAovRoughnessMetallic = builder.createUAV(gbufferC, makeTexture2DUAVDesc());
        shade.gAovLinearDepth = builder.createUAV(linearDepth, makeTexture2DUAVDesc());
        shade.gAovMotionVectors = builder.createUAV(velocityBuffer, makeTexture2DUAVDesc());
        shade.gAovEmissive = builder.createUAV(primaryEmissive, makeTexture2DUAVDesc());
        shade.gAovMaterial = builder.createUAV(sceneTextures.materialAov, makeTexture2DUAVDesc());
        const bool hasPageStreaming = culling.pagePoolBuffer.isValid() && culling.clusterPageFixups.isValid() &&
                                      culling.pageResidencyTable.isValid();
        if (hasPageStreaming)
        {
            shade.gGeometryPagePool = builder.createSRV(
                culling.pagePoolBuffer,
                gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
            );
            shade.gClusterPageFixups = builder.createSRV(
                culling.clusterPageFixups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
                )
            );
            shade.gPageResidencyTable = builder.createSRV(
                culling.pageResidencyTable,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
                )
            );
        }
        addVisBufferShadePass(
            builder,
            shade,
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                       passResources.pipelines,
                                       settings.shaders.visBufferShadeCS,
                                       renderer.m_visBufferShadePipeline },
            tileIndirectArgs,
            hasView && hasSceneInputs,
            hasPageStreaming
        );
    }
    else
    {
        DeferredLightingParams lighting{};
        LightingGlobals& globals = lighting.globals;
        rendercore::toGpuColumnMajor(invJitteredVP, globals.inverseViewProjection);
        rendercore::toGpuColumnMajor(cascadeVP, globals.cascadeViewProj);
        gp::memory::copyMemory(globals.cascadeSplits, cascadeSplits, sizeof(globals.cascadeSplits));
        globals.shadowParams[0] = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
        globals.shadowParams[1] = 0.015f;
        globals.shadowParams[2] = 0.0005f;
        globals.shadowParams[3] = static_cast<gp::Float32>(kSkyCaptureQuadrantSize);
        if (hasView)
        {
            gp::memory::copyMemory(
                globals.cameraPosition, shadedView->cameraPosition, sizeof(shadedView->cameraPosition)
            );
            globals.cameraPosition[3] = shadedView->ambientIntensity;
        }
        globals.targetSize[0] = width;
        globals.targetSize[1] = height;
        globals.targetSize[2] = shadeFlags;
        globals.targetSize[3] = std::bit_cast<gp::UInt32>(viewData.preExposure);
        globals.lightGrid = lightGrid.params;
        const bool stochasticOwnsLocalLights =
            requiresGiSceneState(viewData.giMethod) && settings.enableStochasticManyLights &&
            (settings.stochasticManyLightsBlend >= 0.5f) && settings.shaders.stochasticLightsSampleCS.isValid() &&
            settings.shaders.stochasticLightsTraceCS.isValid() && settings.shaders.stochasticLightsDenoiseCS.isValid();
        if (stochasticOwnsLocalLights)
        {
            globals.lightGrid.lights[0] = 0u;
            globals.lightGrid.lights[1] = 0u;
        }
        lighting.gGBufferA = gbufferA;
        lighting.gGBufferB = gbufferB;
        lighting.gGBufferC = gbufferC;
        lighting.gGBufferD = gbufferD;
        lighting.gSceneDepth = sceneDepth;
        const LightGridShaderViews lightingGrid = createLightGridViews(builder, lightGrid);
        lighting.gLightGridCells = lightingGrid.cells;
        lighting.gLightGridIndices = lightingGrid.indices;
        lighting.gLights = lightingGrid.lights;
        lighting.gShadowCascade0 = shadowCascades[0];
        lighting.gShadowCascade1 = shadowCascades[1];
        lighting.gShadowCascade2 = shadowCascades[2];
        lighting.gShadowCascade3 = shadowCascades[3];
        lighting.gVsmShadowMask = vsmShadowMask.isValid() ? vsmShadowMask : shadowCascades[0];
        lighting.gSSAO = ssaoBlurred;
        lighting.gSkyIBL = skyIBL;
        lighting.gEnergyLut = viewData.energyLut;
        lighting.gMaterialTable = builder.createSRV(
            culling.materialTable,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
        );
        lighting.gAovMaterial = sceneTextures.materialAov;
        lighting.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        lighting.gSceneColor = builder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
        static_cast<void>(addClearingComputePass(
            builder,
            "DeferredLighting",
            lighting,
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                       passResources.pipelines,
                                       settings.shaders.lightingCS,
                                       renderer.m_lightingPipeline },
            gp::rdg::RDGGroupCount{ hasView ? getTileCount(width) : 0u, getTileCount(height), 1u },
            &DeferredLightingParams::gSceneColor
        ));
    }

    // 5b. Live Dynamic GI + Stochastic Many-Lights stage (P5.8 + P6.1–P6.5, active under `r.Gi.Method Dynamic|SSGI`).
    addDynamicGiAndStochasticLightingStage(
        builder,
        renderer,
        sceneDepth,
        gbufferA,
        gbufferB,
        gbufferC,
        velocityBuffer,
        ssaoBlurred,
        skyIBL,
        lightGrid.lights,
        gp::math::min(lightGrid.params.lights[0] + lightGrid.params.lights[1], lightGrid.lightCapacity),
        sceneColorHDR
    );

    renderer.m_ptSampleCount = 0u;
    bool isPathTraced = false;
    // 6. Optional Live Hybrid Path Tracing + ReSTIR + Spatiotemporal Denoiser / Reference Mode
    // (`DeferredPathTrace.hlsl`).
    const RenderFrameInputs* const frameInputs = builder.getBlackboard().tryGet<RenderFrameInputs>();
    if (shadedView != nullptr && viewData.usePathTracing && frameInputs != nullptr && frameInputs->scene != nullptr &&
        frameInputs->resources != nullptr && renderer.m_gpuScene != nullptr &&
        renderer.m_gpuScene->getInstanceCount() > 0u)
    {
        if (!renderer.m_lightTree)
        {
            renderer.m_lightTree = gp::makeUnique<LightTreeManager>();
        }

        // The culling stage synced the TLAS through `RayTracingSceneExtension::onSceneUpdate`.
        const RayTracingSceneExtension& rayTracingScene = renderer.m_rayTracingSceneExtension;
        gp::rhi::command::CommandListImmediate& immCmd = gp::rhi::command::getImmediateCommandList();

        const gp::ConstVectorView<GpuLight> sceneLights = frameInputs->scene->getLights();
        const gp::UInt64 lightsHash =
            hashBytes(kHashSeed, sceneLights.data(), static_cast<gp::USize>(sceneLights.size()) * sizeof(GpuLight));
        if (renderer.m_ptLastLightsHash != lightsHash || renderer.m_lightTree->getAnalyticLightsBuffer() == nullptr)
        {
            renderer.m_lightTree->clear();
            // Directional lights reach every point: the shader loops over them in the raster's list, so the table's
            // samples all go to local lights.
            for (const GpuLight& light: sceneLights)
            {
                if (light.type != GpuLightType::Directional)
                {
                    renderer.m_lightTree->addAnalyticLight(light);
                }
            }
            static_cast<void>(renderer.m_lightTree->build());
            static_cast<void>(renderer.m_lightTree->syncToGpu(immCmd));
            renderer.m_ptLastLightsHash = lightsHash;
        }

        if (rayTracingScene.isTlasReady() && renderer.m_lightTree->getAnalyticLightsBuffer() != nullptr &&
            renderer.m_lightTree->getAliasTableBuffer() != nullptr)
        {
            if (renderer.m_host != nullptr)
            {
                gp::rdg::RDGResourcePool& pool = renderer.m_host->getResourcePool();
                if (renderer.m_pendingPtHistory.isValid())
                {
                    if (renderer.m_ptHistory.isValid() && renderer.m_ptHistory != renderer.m_pendingPtHistory)
                    {
                        static_cast<void>(pool.releaseExtractedTexture(renderer.m_ptHistory));
                    }
                    renderer.m_ptHistory = renderer.m_pendingPtHistory;
                    renderer.m_pendingPtHistory = gp::rdg::RDGPooledTextureHandle{};
                }
                if (renderer.m_ptHistory.isValid() &&
                    (renderer.m_ptHistoryWidth != width || renderer.m_ptHistoryHeight != height))
                {
                    static_cast<void>(pool.releaseExtractedTexture(renderer.m_ptHistory));
                    renderer.m_ptHistory = gp::rdg::RDGPooledTextureHandle{};
                }
            }

            const DeferredRenderer::MaterialSwitchPipeline pathTracer =
                renderer.resolveMaterialSwitchPipeline(*frameInputs->resources, true);

            // Restart the accumulation whenever the image it converges to changes. Real-time mode ignores scene edits:
            // its short history follows them.
            const bool refMode = viewData.isPathTracingReference;
            const gp::UInt64 modeKey[] = { refMode ? 1u : 0u, settings.pathTracingTerm, settings.pathTracingSpp };
            gp::UInt64 accumulationKey = hashBytes(lightsHash, modeKey, sizeof(modeKey));
            accumulationKey =
                hashBytes(accumulationKey, &shadedView->viewProjection, sizeof(shadedView->viewProjection));
            accumulationKey = hashBytes(accumulationKey, &pathTracer.shader, sizeof(pathTracer.shader));
            if (refMode)
            {
                const gp::UInt64 sceneKey[] = { frameInputs->resources->getMaterialTableRevision(),
                                                rayTracingScene.getSceneManager()->getRevision() };
                accumulationKey = hashBytes(accumulationKey, sceneKey, sizeof(sceneKey));
                accumulationKey =
                    hashBytes(accumulationKey, &shadedView->ambientIntensity, sizeof(shadedView->ambientIntensity));
                accumulationKey = hashBytes(accumulationKey, &viewData.sky, sizeof(viewData.sky));
            }
            renderer.m_ptAccumFrameCount =
                (renderer.m_ptAccumulationKey == accumulationKey) ? renderer.m_ptAccumFrameCount + 1u : 0u;
            renderer.m_ptAccumulationKey = accumulationKey;

            const RDGTextureHandle ptHistoryOut = builder.createTexture(
                "PathTraceHistory",
                makeTargetDesc("PathTraceHistory", width, height, gp::rhi::PixelFormat::R32G32B32A32_Float, kStorage)
            );
            renderer.m_ptHistoryWidth = width;
            renderer.m_ptHistoryHeight = height;
            builder.queueTextureExtraction(ptHistoryOut, &renderer.m_pendingPtHistory, ResourceAccess::SRVCompute);

            RDGTextureHandle ptHistoryPrev{};
            bool hasValidPtHistory = false;
            if (renderer.m_host != nullptr && renderer.m_ptHistory.isValid() && renderer.m_ptAccumFrameCount > 0u)
            {
                gp::rhi::resource::Texture* const prevTex =
                    renderer.m_host->getResourcePool().resolveTexture(renderer.m_ptHistory);
                if (prevTex != nullptr)
                {
                    ptHistoryPrev = builder.importExternalTexture(
                        "PathTraceHistoryPrev", prevTex, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
                    );
                    hasValidPtHistory = ptHistoryPrev.isValid();
                }
            }
            if (!hasValidPtHistory)
            {
                ptHistoryPrev = sceneColorHDR;
            }

            const RDGBufferHandle ptLightsBuf = builder.importExternalBuffer(
                "LightTreeAnalyticLights",
                renderer.m_lightTree->getAnalyticLightsBuffer(),
                ResourceAccess::SRVCompute,
                ResourceAccess::SRVCompute
            );
            const RDGBufferHandle ptAliasBuf = builder.importExternalBuffer(
                "LightTreeAliasTable",
                renderer.m_lightTree->getAliasTableBuffer(),
                ResourceAccess::SRVCompute,
                ResourceAccess::SRVCompute
            );

            gp::UInt32 ptFlags = 0u;
            if (settings.enableRestir)
            {
                ptFlags |= (1u << 0u);
            }
            if (settings.enableDenoiser)
            {
                ptFlags |= (1u << 1u);
            }
            if (refMode)
            {
                ptFlags |= (1u << 2u);
            }
            if (hasValidPtHistory)
            {
                ptFlags |= (1u << 3u);
            }
            if (settings.pathTracingDebugBounce)
            {
                ptFlags |= (1u << 4u);
            }
            if (settings.pathTracingDebugIndirect)
            {
                ptFlags |= (1u << 5u);
            }
            ptFlags |= gp::math::min(settings.pathTracingTerm, kPathTracingTermCount - 1u) << 8u;

            const gp::UInt32 tlasIndex = rayTracingScene.getTlasBindlessIndex();
            const gp::UInt32 localLightCount = renderer.m_lightTree->getHeader().analyticLightCount;
            const PathTracerGeometryBda poolBda =
                capturePathTracerGeometryBda(frameInputs->resources->getGeometryPool());
            // Hits resolve against LOD 0 instance data: the GPU scene's copy follows the raster's LOD selection.
            gp::rhi::resource::Buffer* const hitInstances = rayTracingScene.getHitInstanceBuffer();
            const RDGBufferHandle ptInstBuf =
                (hitInstances != nullptr)
                    ? builder.importExternalBuffer(
                          "RayTracingHitInstances", hitInstances, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
                      )
                    : RDGBufferHandle{};
            const RDGBufferHandle ptWorldBuf = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
            const gp::UInt32 ptInstCount = renderer.m_gpuScene->getInstanceCount();
            const gp::UInt32 ptMatCount = renderer.m_gpuScene->getMaterialCount();

            if (ptInstBuf.isValid() && ptWorldBuf.isValid() && culling.materialTable.isValid())
            {
                LivePathTraceParams pathTrace{};
                LivePathTraceGlobals& globals = pathTrace.globals;
                rendercore::toGpuColumnMajor(invJitteredVP, globals.invViewProj);
                gp::memory::copyMemory(
                    globals.cameraPosition, shadedView->cameraPosition, sizeof(shadedView->cameraPosition)
                );
                globals.cameraPosition[3] = viewData.preExposure;
                gp::memory::copyMemory(globals.sunDirection, viewData.sky.proceduralSun, sizeof(globals.sunDirection));
                globals.atmosphere = atmosphere.params;
                globals.viewportAndFrame[0] = width;
                globals.viewportAndFrame[1] = height;
                globals.viewportAndFrame[2] = shadedView->frameIndex;
                globals.viewportAndFrame[3] = renderer.m_ptAccumFrameCount;
                globals.pathParams[0] = settings.pathTracingMaxBounces;
                globals.pathParams[1] = settings.pathTracingSpp;
                globals.pathParams[2] = tlasIndex;
                globals.pathParams[3] = ptFlags;
                globals.lightParams[0] = localLightCount;
                globals.lightParams[1] = lightGrid.params.lights[0];
                globals.lightParams[2] = ptInstCount;
                globals.lightParams[3] = ptMatCount;
                // The raster LOD may sit this many pixels off the LOD0 ray tracing mesh.
                globals.rayParams[0] =
                    culling.useClusterDag ? settings.clusterDagMaxPixelsPerEdge : settings.lodErrorThresholdPx;
                globals.rayParams[1] = 2.0f * shadedView->tanHalfFov / static_cast<gp::Float32>(height);
                globals.rayParams[2] = shadedView->timeSeconds;
                globals.rayParams[3] = shadedView->ambientIntensity;
                globals.geometryPool = poolBda;
                pathTrace.gSceneDepth = sceneDepth;
                pathTrace.gGBufferA = gbufferA;
                pathTrace.gGBufferB = gbufferB;
                pathTrace.gGBufferC = gbufferC;
                pathTrace.gVelocity = velocityBuffer;
                pathTrace.gLinearClampSampler = renderer.m_clampLinearSampler.get();
                // Without a history (flag bit 3 clear) the shader never samples it: the sky atlas keeps the descriptor
                // valid without reading the scene color the pass writes.
                pathTrace.gPrevHistory = hasValidPtHistory ? ptHistoryPrev : skyIBL;
                // The procedural sky reads no table: the atlas keeps both descriptors valid.
                pathTrace.gAtmosphereTransmittance = atmosphere.hasTables() ? atmosphere.transmittance : skyIBL;
                pathTrace.gAtmosphereSkyView = atmosphere.hasTables() ? atmosphere.skyView : skyIBL;
                pathTrace.gInstanceData = builder.createSRV(
                    ptInstBuf,
                    makeStructuredBufferSRVDesc(
                        GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity
                    )
                );
                pathTrace.gWorldFromLocal = builder.createSRV(
                    ptWorldBuf,
                    makeStructuredBufferSRVDesc(
                        GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity
                    )
                );
                pathTrace.gMaterialTable = builder.createSRV(
                    culling.materialTable,
                    makeStructuredBufferSRVDesc(
                        static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity
                    )
                );
                pathTrace.gAnalyticLights = builder.createSRV(
                    ptLightsBuf,
                    makeStructuredBufferSRVDesc(
                        static_cast<gp::UInt32>(sizeof(GpuLight)), gp::math::max(localLightCount, 1u)
                    )
                );
                pathTrace.gAliasTable = builder.createSRV(
                    ptAliasBuf,
                    makeStructuredBufferSRVDesc(
                        static_cast<gp::UInt32>(sizeof(LightAliasEntry)), gp::math::max(localLightCount, 1u)
                    )
                );
                pathTrace.gRasterLights = builder.createSRV(
                    lightGrid.lights,
                    makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuLight)), lightGrid.lightCapacity)
                );
                pathTrace.gOutSceneColorHDR = builder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
                pathTrace.gOutHistory = builder.createUAV(ptHistoryOut, makeTexture2DUAVDesc());
                pathTrace.gPrimaryEmissive = primaryEmissive;
                pathTrace.gEnergyLut = viewData.energyLut;
                pathTrace.gAovMaterial = sceneTextures.materialAov;
                pathTrace.gMaterialSampler = renderer.m_materialSampler.get();
                if (culling.materialParameters.isValid())
                {
                    pathTrace.gMaterialParameters = builder.createSRV(
                        culling.materialParameters,
                        gp::rhi::view::ViewDesc::createBufferSRV()
                            .setType(gp::rhi::view::BufferViewType::Raw)
                            .asViewDesc()
                    );
                }
                const gp::UInt32 frameSamples = gp::math::clamp(settings.pathTracingSpp, 1u, 8u);
                isPathTraced = true;
                renderer.m_ptSampleCount = refMode ? (renderer.m_ptAccumFrameCount + 1u) * frameSamples : frameSamples;
                static_cast<void>(gp::rdg::addComputePass(
                    builder,
                    "PathTracing",
                    pathTrace,
                    gp::rdg::RDGComputeShader{
                      passResources.shaders, passResources.pipelines, pathTracer.shader, pathTracer.pipeline },
                    gp::rdg::RDGGroupCount{ getGroupCount(width, 8u), getGroupCount(height, 8u), 1u }
                ));
            }
        }
    }

    // 7. Air in front of everything lit so far, sky behind it. A path traced image has its sky, and a single lighting
    // term is compared without air.
    const bool isSingleTerm = isPathTraced && settings.pathTracingTerm != static_cast<gp::UInt32>(PathTracingTerm::All);
    if (atmosphere.hasTables() && !isSingleTerm)
    {
        addAtmosphereApplyPass(
            builder,
            atmosphereShaders,
            atmosphereInputs,
            atmosphere,
            sceneDepth,
            sceneColorHDR,
            width,
            height,
            !isPathTraced
        );
    }

    LightingData& lighting = builder.getBlackboard().create<LightingData>();
    lighting.sceneColorHDR = sceneColorHDR;
    lighting.ssao = ssaoBlurred;
    lighting.skyIBL = skyIBL;
    lighting.lightGrid = lightGrid;
}

}   // namespace gp::renderer
