// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file DebugOutputPasses.cpp
/// @brief Output stage: exactly one fullscreen pass writes the frame's output target. It is `DebugTextureInspect` when
///        an RDG texture is picked, `BufferVisualization` when a debug view is on, and `Tonemap` otherwise; after
///        `Tonemap`, `SelectionMaskResolve` + `SelectionOutline` draw the editor selection's outline over it. Shader
///        print's overlay is composited last, and the frame's GPU messages are queued for readback.
/// @details Runs last because it reads every other contract (and may inspect any texture by name). The target is
///          `SceneViewOutput::colorTarget`, else the backbuffer, else (headless) a transient `SceneColorLDR` kept alive
///          with `NeverCull`. It completes `SceneTextures::sceneColor` for callbacks registered after the renderer.

#include "atmosphere/AtmospherePasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "debug/ShaderPrint.hpp"
#include "debug/virtualgeometry/VirtualGeometryInspectPasses.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/FullscreenDraw.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGHost.hpp"
#include "memory/Memory.hpp"
#include "postprocess/CombineLuts.hpp"
#include "postprocess/LocalExposure.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"   // IWYU pragma: keep
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <cmath>

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `Tonemap.hlsl`.
struct TonemapGlobals
{
    gp::Float32 params[4];
    gp::Float32 postParams[4];
    gp::Float32 localExposure[4];
};

/// @brief `$Globals` of `BufferVisualization.hlsl`.
struct BufferVisualizationGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 cascadeSplits[4];
    gp::Float32 shadowParams[4];
    gp::Float32 cameraPosition[4];
    gp::Float32 params[4];
    gp::UInt32 mode[4];
    LightGridParams lightGrid;
};

/// @brief `$Globals` of `DebugInspect.hlsl`.
struct DebugInspectGlobals
{
    gp::Float32 params[4];
};

static_assert(DeferredRenderer::kShadowCascadeCount == 4u, "BufferVisualization.hlsl declares four cascade textures.");

/// @brief Shader parameters of `BufferVisualization.hlsl`.
GP_BEGIN_SHADER_PARAMS(BufferVisualizationParams)
GP_CONSTANTS(BufferVisualizationGlobals, globals)
GP_TEXTURE(gSceneColorHDR)
GP_TEXTURE(gGBufferA)
GP_TEXTURE(gGBufferB)
GP_TEXTURE(gGBufferC)
GP_TEXTURE(gSceneDepth)
GP_SRV_BUFFER(gLightGridCells)
GP_TEXTURE(gSSAO)
GP_TEXTURE(gVelocity)
GP_TEXTURE(gBloom)
GP_TEXTURE(gShadowCascade0)
GP_TEXTURE(gShadowCascade1)
GP_TEXTURE(gShadowCascade2)
GP_TEXTURE(gShadowCascade3)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gClusterPageFixups)
GP_SRV_BUFFER(gPageResidencyTable)
GP_SRV_BUFFER(gMaterialTable)
GP_TEXTURE(gVsmMarkedPages)
GP_TEXTURE(gAtmosphereTransmittance)
GP_TEXTURE(gAtmosphereMultiScattering)
GP_TEXTURE(gAtmosphereSkyView)
GP_TEXTURE(gAtmosphereAerialPerspective)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `Tonemap.hlsl`.
GP_BEGIN_SHADER_PARAMS(TonemapParams)
GP_CONSTANTS(TonemapGlobals, globals)
GP_TEXTURE(gSceneColorHDR)
GP_TEXTURE(gBloom)
GP_SAMPLER(gLinearClampSampler)
GP_SRV_BUFFER(gExposure)
GP_TEXTURE(gLocalExposureGrid)
GP_TEXTURE(gColorLut)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `SelectionOutline.hlsl`.
struct SelectionOutlineGlobals
{
    gp::Float32 color[4];
    gp::Float32 params[4];
    gp::UInt32 selection[4];
};

/// @brief Shader parameters of `SelectionOutline.hlsl` (`resolvePS` binds all of them, `mainPS` the mask and sampler).
GP_BEGIN_SHADER_PARAMS(SelectionOutlineParams)
GP_CONSTANTS(SelectionOutlineGlobals, globals)
GP_TEXTURE(gSelectionMask)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_TEXTURE(gVelocity)
GP_END_SHADER_PARAMS()

/// @brief Weight of the current frame in the temporal selection mask (TAA's own blend factor).
constexpr gp::Float32 kSelectionMaskBlend = 0.1f;

/// @brief Display-referred (sRGB-encoded) selection outline color: amber-yellow.
constexpr gp::Float32 kSelectionOutlineColor[3] = { 1.0f, 0.75f, 0.05f };

/// @brief Shader parameters of `DebugInspect.hlsl`.
GP_BEGIN_SHADER_PARAMS(DebugInspectParams)
GP_CONSTANTS(DebugInspectGlobals, globals)
GP_TEXTURE(gInspectTexture)
GP_SAMPLER(gPointClampSampler)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `ShaderPrintDraw.hlsl:compositePS`.
GP_BEGIN_SHADER_PARAMS(ShaderPrintCompositeParams)
GP_CONSTANTS(ShaderPrintDrawGlobals, globals)
GP_TEXTURE(gShaderPrintOverlayTexture)
GP_END_SHADER_PARAMS()

/// @brief Selects the `DebugInspect.hlsl` visualization mode matching `format`.
[[nodiscard]] gp::Float32 selectDebugInspectMode(const gp::rhi::PixelFormat format) noexcept
{
    switch (format)
    {
    case gp::rhi::PixelFormat::R16G16B16A16_Float:
        return 1.0f;
    case gp::rhi::PixelFormat::D32_Float:
    case gp::rhi::PixelFormat::R32_Float:
        return 2.0f;
    case gp::rhi::PixelFormat::R8_UNorm:
        return 3.0f;
    case gp::rhi::PixelFormat::R16G16_Float:
        return 4.0f;
    default:
        return 0.0f;
    }
}

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addOutputPasses(
    gp::rdg::RDGBuilder& builder, const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "Output");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const view = viewData.view;
    const bool canShade = view != nullptr;
    const bool isVisualizing = viewData.isVisualizing;
    const bool hasDebugInspectRequest = viewData.hasDebugInspectRequest;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const math::Matrix4x4F& invJitteredVP = viewData.invJitteredViewProj;
    const math::Matrix4x4F(&cascadeVP)[kShadowCascadeCount] = viewData.cascadeViewProj;
    const gp::Float32(&cascadeSplits)[4] = viewData.cascadeSplits;

    SceneTextures& sceneTextures = builder.getBlackboard().get<SceneTextures>();
    const RDGTextureHandle sceneDepth = sceneTextures.sceneDepth;
    const RDGTextureHandle visibilityBuffer = sceneTextures.visibilityBuffer;
    const RDGTextureHandle gbufferA = sceneTextures.gbuffers[0];
    const RDGTextureHandle gbufferB = sceneTextures.gbuffers[1];
    const RDGTextureHandle gbufferC = sceneTextures.gbuffers[2];
    const RDGTextureHandle velocityBuffer = sceneTextures.velocity;

    const CullingData& culling = builder.getBlackboard().get<CullingData>();

    const ShadowData& shadows = builder.getBlackboard().get<ShadowData>();
    const gp::UInt32 shadowMapSize = shadows.mapSize;
    const RDGTextureHandle(&shadowCascades)[kShadowCascadeCount] = shadows.cascades;

    const LightingData& lighting = builder.getBlackboard().get<LightingData>();
    const LightGridData& lightGrid = lighting.lightGrid;
    const RDGTextureHandle ssaoBlurred = lighting.ssao;

    const PostProcessData& post = builder.getBlackboard().get<PostProcessData>();
    const RDGTextureHandle sceneColorTAA = post.sceneColorTAA;
    const RDGTextureHandle bloom = post.bloom;
    const RDGBufferHandle exposureBuffer = post.exposureBuffer;

    // Wave 9: Tonemap (or BufferVisualization / DebugTextureInspect) -> Output
    const SceneViewOutput* const viewOutput = builder.getBlackboard().tryGet<SceneViewOutput>();
    const RDGTextureHandle target =
        (viewOutput != nullptr && viewOutput->colorTarget.isValid()) ? viewOutput->colorTarget : backBuffer;

    const bool isHeadless = !target.isValid();
    const RDGTextureHandle output =
        isHeadless
            ? builder.createTexture(
                  "SceneColorLDR",
                  makeTargetDesc("SceneColorLDR", width, height, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kRenderTarget)
              )
            : target;

    // Every output draw shares the pipeline built for the output format; each pass picks its pixel shader.
    FullscreenDraw outputDraw{};
    outputDraw.resources = passResources;
    TonemapGlobals tonemapGlobals{};
    DisplayEncoding encoding = DisplayEncoding::Srgb;

    RDGTextureHandle debugInspectTarget{};
    gp::Float32 debugInspectMode = 0.0f;
    renderer.m_visualizeCapture.end(builder);
    if (hasDebugInspectRequest)
    {
        // A requested version is the capture taken after its writer; version 0 is the texture's final content.
        const RDGTextureHandle candidate = (view->debugInspectVersion > 0u)
                                               ? renderer.m_visualizeCapture.getCapture()
                                               : builder.findTextureByName(view->debugInspectTexture);
        const gp::rdg::RDGTextureNode* const candidateNode =
            candidate.isValid() ? builder.getTextureNode(candidate) : nullptr;
        if (candidateNode != nullptr && candidate != output &&
            candidateNode->desc.dimension == gp::rhi::resource::TextureDimension::Texture2D &&
            candidateNode->desc.arraySize == 1u &&
            (candidateNode->desc.flags & TextureCreateFlags::ShaderResource) != TextureCreateFlags::None)
        {
            debugInspectTarget = candidate;
            debugInspectMode = selectDebugInspectMode(candidateNode->desc.format);
        }
    }
    const bool isInspectingTexture = debugInspectTarget.isValid();

    const gp::rdg::RDGTextureNode* const outputNode = builder.getTextureNode(output);
    if (canShade && outputNode != nullptr)
    {
        const gp::rhi::resource::TextureDesc& outputDesc = outputNode->desc;
        const ShaderAssetHandle outputShader = isInspectingTexture ? settings.shaders.debugInspectPS
                                               : isVisualizing     ? settings.shaders.bufferVisualizationPS
                                                                   : settings.shaders.tonemapPS;
        outputDraw.pipeline = renderer.findOrRegisterOutputPipeline(outputDesc.format, outputDesc.flags, outputShader);
        outputDraw.outputWidth = static_cast<gp::UInt32>(outputDesc.extent.x);
        outputDraw.outputHeight = static_cast<gp::UInt32>(outputDesc.extent.y);
        const gp::Float32 outW = static_cast<gp::Float32>((outputDraw.outputWidth > 0u) ? outputDraw.outputWidth : 1u);
        const gp::Float32 outH =
            static_cast<gp::Float32>((outputDraw.outputHeight > 0u) ? outputDraw.outputHeight : 1u);
        tonemapGlobals.params[0] = static_cast<gp::Float32>(width) / outW;
        tonemapGlobals.params[1] = static_cast<gp::Float32>(height) / outH;
        if (viewOutput != nullptr && viewOutput->colorTarget.isValid())
        {
            encoding = viewOutput->encoding;
        }
        else if (!isHeadless && gp::rhi::getRHIGlobals().isHDREnabled)
        {
            // The swapchain got the high dynamic range color space it asked for; its format tells which.
            encoding = (outputDesc.format == gp::rhi::PixelFormat::R16G16B16A16_Float) ? DisplayEncoding::ScRgb
                                                                                       : DisplayEncoding::Pq;
        }
        if ((outputDesc.flags & TextureCreateFlags::SRGB) != TextureCreateFlags::None)
        {
            encoding = DisplayEncoding::Linear;
        }
        tonemapGlobals.params[2] = gp::math::max(settings.displayPaperWhiteNits, 1.0f);
        tonemapGlobals.params[3] = static_cast<gp::Float32>(encoding);
        tonemapGlobals.postParams[0] = settings.enableBloom ? settings.bloomIntensity : 0.0f;
        tonemapGlobals.postParams[1] = viewData.lastExposureScale / viewData.preExposure;
        tonemapGlobals.postParams[2] = 1.0f / outW;
        tonemapGlobals.postParams[3] = 1.0f / outH;
        const gp::Float32 tileSize = static_cast<gp::Float32>(kLocalExposureTileSize);
        tonemapGlobals.localExposure[0] = settings.enableLocalExposure ? settings.localExposureHighlights : 1.0f;
        tonemapGlobals.localExposure[1] = settings.enableLocalExposure ? settings.localExposureShadows : 1.0f;
        tonemapGlobals.localExposure[2] =
            static_cast<gp::Float32>(width) /
            (tileSize * static_cast<gp::Float32>(gp::math::divideAndRoundUp(width, kLocalExposureTileSize)));
        tonemapGlobals.localExposure[3] =
            static_cast<gp::Float32>(height) /
            (tileSize * static_cast<gp::Float32>(gp::math::divideAndRoundUp(height, kLocalExposureTileSize)));
    }

    const bool writesEveryPixel = outputDraw.pipeline.isValid();
    if (isInspectingTexture && writesEveryPixel)
    {
        DebugInspectParams inspect{};
        inspect.globals.params[0] = tonemapGlobals.postParams[2];
        inspect.globals.params[1] = tonemapGlobals.postParams[3];
        inspect.globals.params[2] = debugInspectMode;
        inspect.globals.params[3] = (encoding == DisplayEncoding::Linear) ? 0.0f : 1.0f;
        inspect.gInspectTexture = debugInspectTarget;
        inspect.gPointClampSampler = renderer.m_clampPointSampler.get();
        FullscreenDraw inspectDraw = outputDraw;
        inspectDraw.pixelShader = settings.shaders.debugInspectPS;
        static_cast<void>(addFullscreenPass(
            builder, "DebugTextureInspect", inspectDraw, inspect, output, RenderTargetLoadAction::NoAction
        ));
    }
    else if (isVisualizing && writesEveryPixel)
    {
        RDGTextureHandle visBufferInput = visibilityBuffer;
        if (!visBufferInput.isValid())
        {
            const gp::rhi::resource::TextureDesc fallbackDesc =
                TextureCreateDesc::create2D("VisibilityBufferFallback", 1, 1, kVisBufferFormat)
                    .setFlags(kRenderTarget)
                    .setClearValue(gp::rhi::resource::ClearValueBinding::kTransparent);
            visBufferInput = builder.createTexture("VisibilityBufferFallback", fallbackDesc);

            struct VisBufferFallbackPassData
            {};

            static_cast<void>(builder.addPass<VisBufferFallbackPassData>(
                "VisBufferFallbackClear",
                RDGPassFlags::Raster,
                [visBufferInput](RDGPassBuilder& passBuilder, [[maybe_unused]] VisBufferFallbackPassData& passData)
                    -> void
            {
                static_cast<void>(passBuilder.writeRenderTarget(
                    0u, visBufferInput, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
                ));
            },
                []([[maybe_unused]] const RDGPassExecutionContext& ctx,
                   [[maybe_unused]] const VisBufferFallbackPassData& passData) -> void
            {
            }
            ));
        }

        RDGTextureHandle visGbufferA = gbufferA;
        RDGTextureHandle visGbufferB = gbufferB;
        RDGTextureHandle visGbufferC = gbufferC;
        if (!visGbufferA.isValid() || !visGbufferB.isValid() || !visGbufferC.isValid())
        {
            const RDGTextureHandle gbufFallback = builder.createTexture(
                "GBufferFallback",
                makeTargetDesc("GBufferFallback", 1u, 1u, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kRenderTarget)
            );

            struct GBufferFallbackPassData
            {};

            static_cast<void>(builder.addPass<GBufferFallbackPassData>(
                "GBufferFallbackClear",
                RDGPassFlags::Raster,
                [gbufFallback](RDGPassBuilder& passBuilder, [[maybe_unused]] GBufferFallbackPassData& passData) -> void
            {
                static_cast<void>(passBuilder.writeRenderTarget(
                    0u, gbufFallback, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
                ));
            },
                []([[maybe_unused]] const RDGPassExecutionContext& ctx,
                   [[maybe_unused]] const GBufferFallbackPassData& passData) -> void
            {
            }
            ));
            if (!visGbufferA.isValid())
            {
                visGbufferA = gbufFallback;
            }
            if (!visGbufferB.isValid())
            {
                visGbufferB = gbufFallback;
            }
            if (!visGbufferC.isValid())
            {
                visGbufferC = gbufFallback;
            }
        }

        BufferVisualizationParams visualization{};
        BufferVisualizationGlobals& globals = visualization.globals;
        rendercore::toGpuColumnMajor(invJitteredVP, globals.inverseViewProjection);
        rendercore::toGpuColumnMajor(cascadeVP, globals.cascadeViewProj);
        gp::memory::copyMemory(globals.cascadeSplits, cascadeSplits, sizeof(globals.cascadeSplits));
        globals.shadowParams[0] = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
        globals.shadowParams[1] = 0.015f;
        globals.shadowParams[2] = 0.0005f;
        globals.shadowParams[3] = viewData.preExposure;
        gp::memory::copyMemory(globals.cameraPosition, view->cameraPosition, sizeof(globals.cameraPosition));
        globals.cameraPosition[3] = view->visualizationDepthRange;
        globals.params[0] = static_cast<gp::Float32>(outputDraw.outputWidth);
        globals.params[1] = static_cast<gp::Float32>(outputDraw.outputHeight);
        globals.params[2] = viewData.lastExposureScale / viewData.preExposure;
        globals.params[3] = (encoding == DisplayEncoding::Linear) ? 0.0f : 1.0f;
        globals.mode[0] =
            static_cast<gp::UInt32>(view->visualization) - static_cast<gp::UInt32>(BufferVisualization::Overview);
        globals.lightGrid = lightGrid.params;
        globals.mode[2] = width;
        globals.mode[3] = height;
        visualization.gSceneColorHDR = sceneColorTAA;
        visualization.gGBufferA = visGbufferA;
        visualization.gGBufferB = visGbufferB;
        visualization.gGBufferC = visGbufferC;
        visualization.gSceneDepth = sceneDepth;
        visualization.gLightGridCells = builder.createSRV(
            lightGrid.cells, makeStructuredBufferSRVDesc(sizeof(gp::UInt32) * 2u, lightGrid.getCellEntryCount())
        );
        visualization.gSSAO = ssaoBlurred;
        visualization.gVelocity = velocityBuffer;
        visualization.gBloom = bloom;
        visualization.gShadowCascade0 = shadowCascades[0];
        visualization.gShadowCascade1 = shadowCascades[1];
        visualization.gShadowCascade2 = shadowCascades[2];
        visualization.gShadowCascade3 = shadowCascades[3];
        visualization.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        visualization.gVisibilityBuffer = visBufferInput;
        visualization.gVisibleClusters = builder.createSRV(
            culling.visibleClusters,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
            )
        );
        const bool hasPageStreaming = culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid();
        if (hasPageStreaming)
        {
            visualization.gClusterPageFixups = builder.createSRV(
                culling.clusterPageFixups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
                )
            );
            visualization.gPageResidencyTable = builder.createSRV(
                culling.pageResidencyTable,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
                )
            );
        }
        const bool hasMaterialTable = culling.materialTable.isValid();
        if (hasMaterialTable)
        {
            visualization.gMaterialTable = builder.createSRV(
                culling.materialTable,
                makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
            );
        }
        const VsmFrameData* const vsmFrame = builder.getBlackboard().tryGet<VsmFrameData>();
        visualization.gVsmMarkedPages =
            (vsmFrame != nullptr && vsmFrame->markedPagesVis.isValid()) ? vsmFrame->markedPagesVis : visBufferInput;
        const AtmosphereFrameData* const atmosphere = builder.getBlackboard().tryGet<AtmosphereFrameData>();
        if (atmosphere != nullptr && atmosphere->hasTables())
        {
            visualization.gAtmosphereTransmittance = atmosphere->transmittance;
            visualization.gAtmosphereMultiScattering = atmosphere->multiScattering;
            visualization.gAtmosphereSkyView = atmosphere->skyView;
            visualization.gAtmosphereAerialPerspective = atmosphere->aerialPerspective;
        }
        else
        {
            // The procedural sky has no tables, but the shader declares them: black ones stand in.
            constexpr gp::rhi::PixelFormat kFormat = gp::rhi::PixelFormat::R16G16B16A16_Float;
            const RDGTextureHandle table = builder.createTexture(
                "NoAtmosphereTable", makeTargetDesc("NoAtmosphereTable", 1u, 1u, kFormat, kStorage)
            );
            const RDGTextureHandle volume = builder.createTexture(
                "NoAtmosphereVolume",
                gp::rhi::resource::TextureCreateDesc::create3D("NoAtmosphereVolume", 1, 1, 1, kFormat)
                    .setFlags(kStorage)
            );
            const gp::math::Vector4<gp::Float32> black(0.0f, 0.0f, 0.0f, 0.0f);
            static_cast<void>(gp::rdg::addClearUavPass(builder, table, black));
            static_cast<void>(gp::rdg::addClearUavPass(builder, volume, black));
            visualization.gAtmosphereTransmittance = table;
            visualization.gAtmosphereMultiScattering = table;
            visualization.gAtmosphereSkyView = table;
            visualization.gAtmosphereAerialPerspective = volume;
        }
        FullscreenDraw visualizationDraw = outputDraw;
        visualizationDraw.pixelShader = settings.shaders.bufferVisualizationPS;
        // Without page streaming or material table, optional views stay unbound.
        static_cast<void>(addFullscreenPass(
            builder,
            "BufferVisualization",
            visualizationDraw,
            visualization,
            output,
            RenderTargetLoadAction::NoAction,
            RDGPassFlags::None,
            !(hasPageStreaming && hasMaterialTable)
        ));
    }
    else
    {
        TonemapParams tonemap{};
        tonemap.globals = tonemapGlobals;
        tonemap.gSceneColorHDR = sceneColorTAA;
        tonemap.gBloom = bloom;
        tonemap.gLocalExposureGrid = post.localExposureGrid;
        tonemap.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        tonemap.gExposure = builder.createSRV(
            exposureBuffer, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 4u)
        );
        if (writesEveryPixel)
        {
            ColorGrading grading{};
            grading.temperature = settings.colorTemperature;
            grading.tint = settings.colorTint;
            grading.saturation = settings.colorSaturation;
            grading.contrast = settings.colorContrast;
            grading.gain = settings.colorGain;
            grading.gamma = settings.colorGamma;
            grading.useNeutralToneCurve = settings.useNeutralToneCurve;
            grading.peakWhites =
                isHighDynamicRange(encoding) ? settings.displayPeakNits / tonemapGlobals.params[2] : 1.0f;
            tonemap.gColorLut = addCombineLutsPass(
                builder,
                renderer.m_colorLut,
                grading,
                gp::rdg::RDGComputeShader{ passResources.shaders,
                                           passResources.pipelines,
                                           settings.shaders.combineLutsCS,
                                           renderer.m_combineLutsPipeline }
            );
        }
        FullscreenDraw tonemapDraw = outputDraw;
        tonemapDraw.pixelShader = settings.shaders.tonemapPS;
        static_cast<void>(addFullscreenPass(
            builder,
            "Tonemap",
            tonemapDraw,
            tonemap,
            output,
            writesEveryPixel ? RenderTargetLoadAction::NoAction : RenderTargetLoadAction::Clear,
            isHeadless ? RDGPassFlags::NeverCull : RDGPassFlags::None
        ));
    }

    // Editor selection outline over the lit image (debug views remap the screen, so they get none).
    gp::UInt32 selectionFirstDraw = 0u;
    gp::UInt32 selectionDrawCount = 0u;
    const bool hasSelection =
        canShade && view->selectedInstance.isValid() && view->scene != nullptr && view->gpuScene != nullptr &&
        view->gpuScene->findDrawRange(
            view->scene->findInstanceIndex(view->selectedInstance), selectionFirstDraw, selectionDrawCount
        ) &&
        selectionDrawCount > 0u;
    const bool drawsSelectionOutline =
        hasSelection && writesEveryPixel && !isInspectingTexture && !isVisualizing &&
        settings.shaders.selectionOutlinePS.isValid() && settings.shaders.selectionMaskResolvePS.isValid() &&
        visibilityBuffer.isValid() && culling.visibleClusters.isValid() && velocityBuffer.isValid();

    // Rotate the selection mask history like TAA's; drop it on resize, and when nothing is outlined, so a later
    // selection never blends in a stale mask.
    RDGTextureHandle selectionHistoryPrev{};
    if (renderer.m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& pool = renderer.m_host->getResourcePool();
        if (renderer.m_pendingSelectionHistory.isValid())
        {
            if (renderer.m_selectionHistory.isValid() &&
                renderer.m_selectionHistory != renderer.m_pendingSelectionHistory)
            {
                static_cast<void>(pool.releaseExtractedTexture(renderer.m_selectionHistory));
            }
            renderer.m_selectionHistory = renderer.m_pendingSelectionHistory;
            renderer.m_pendingSelectionHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (renderer.m_selectionHistory.isValid() &&
            (!drawsSelectionOutline || renderer.m_selectionHistoryWidth != width ||
             renderer.m_selectionHistoryHeight != height))
        {
            static_cast<void>(pool.releaseExtractedTexture(renderer.m_selectionHistory));
            renderer.m_selectionHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (drawsSelectionOutline && renderer.m_selectionHistory.isValid())
        {
            gp::rhi::resource::Texture* const prevTexture =
                renderer.m_host->getResourcePool().resolveTexture(renderer.m_selectionHistory);
            if (prevTexture != nullptr)
            {
                selectionHistoryPrev = builder.importExternalTexture(
                    "SelectionMaskPrev", prevTexture, ResourceAccess::SRVGraphicsPixel, ResourceAccess::SRVGraphicsPixel
                );
            }
        }
    }

    if (drawsSelectionOutline)
    {
        const RDGTextureHandle selectionMask = builder.createTexture(
            "SelectionMask",
            makeTargetDesc("SelectionMask", width, height, gp::rhi::PixelFormat::R8_UNorm, kRenderTarget)
        );
        renderer.m_selectionHistoryWidth = width;
        renderer.m_selectionHistoryHeight = height;
        builder.queueTextureExtraction(
            selectionMask, &renderer.m_pendingSelectionHistory, ResourceAccess::SRVGraphicsPixel
        );
        const bool hasHistory = selectionHistoryPrev.isValid();

        SelectionOutlineParams resolve{};
        resolve.globals.params[0] = 1.0f;
        resolve.globals.params[1] = 1.0f;
        resolve.globals.params[2] = hasHistory ? 1.0f : 0.0f;
        resolve.globals.params[3] = kSelectionMaskBlend;
        resolve.globals.selection[0] = selectionFirstDraw;
        resolve.globals.selection[1] = selectionDrawCount;
        resolve.globals.selection[2] = width;
        resolve.globals.selection[3] = height;
        // Without a history the shader never samples it: velocity just keeps the descriptor valid.
        resolve.gSelectionMask = hasHistory ? selectionHistoryPrev : velocityBuffer;
        resolve.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        resolve.gVisibilityBuffer = visibilityBuffer;
        resolve.gVisibleClusters = builder.createSRV(
            culling.visibleClusters,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
            )
        );
        resolve.gVelocity = velocityBuffer;
        FullscreenDraw resolveDraw{};
        resolveDraw.resources = passResources;
        resolveDraw.pipeline = renderer.findOrRegisterOutputPipeline(
            gp::rhi::PixelFormat::R8_UNorm, kRenderTarget, settings.shaders.selectionMaskResolvePS
        );
        resolveDraw.pixelShader = settings.shaders.selectionMaskResolvePS;
        resolveDraw.outputWidth = width;
        resolveDraw.outputHeight = height;
        static_cast<void>(addFullscreenPass(
            builder, "SelectionMaskResolve", resolveDraw, resolve, selectionMask, RenderTargetLoadAction::NoAction
        ));

        SelectionOutlineParams outline{};
        // An sRGB target encodes on write: hand it the linear value of the display color.
        const bool isSRGBTarget = tonemapGlobals.params[3] < 0.5f;
        for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
        {
            const gp::Float32 encoded = kSelectionOutlineColor[channel];
            outline.globals.color[channel] = isSRGBTarget ? std::pow(encoded, 2.2f) : encoded;
        }
        outline.globals.color[3] = 1.0f;
        outline.globals.params[0] = tonemapGlobals.params[0];
        outline.globals.params[1] = tonemapGlobals.params[1];
        outline.globals.selection[2] = width;
        outline.globals.selection[3] = height;
        outline.gSelectionMask = selectionMask;
        outline.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        FullscreenDraw outlineDraw = outputDraw;
        outlineDraw.pipeline = renderer.findOrRegisterOutputPipeline(
            outputNode->desc.format, outputNode->desc.flags, settings.shaders.selectionOutlinePS
        );
        outlineDraw.pixelShader = settings.shaders.selectionOutlinePS;
        static_cast<void>(
            addFullscreenPass(builder, "SelectionOutline", outlineDraw, outline, output, RenderTargetLoadAction::Load)
        );
    }

    // P3.9 Virtual Geometry pixel picker + hierarchy-depth histogram (runs before ShaderPrint composite so the
    // picked crosshair/HUD glyphs are composited on the same frame).
    if (renderer.m_vgInspectEnabled && canShade && visibilityBuffer.isValid() && renderer.m_vgInspectPipeline.isValid())
    {
        static_cast<void>(renderer.m_vgInspectReadback.tryRead(builder.getFrameIndex(), renderer.m_lastVgInspectData));
        addVirtualGeometryInspectPass(
            builder,
            renderer.m_vgInspectPipeline,
            viewData,
            culling,
            visibilityBuffer,
            renderer.m_vgInspectPickX,
            renderer.m_vgInspectPickY,
            renderer.m_vgInspectReadback
        );
    }

    if (viewData.shaderPrint.isValid() && writesEveryPixel)
    {
        const ShaderPrintDrawGlobals printGlobals = makeShaderPrintDrawGlobals(
            view->viewProjection, outputDraw.outputWidth, outputDraw.outputHeight, tonemapGlobals.params[3] < 0.5f
        );
        const ShaderPrintShaders printShaders{
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                      passResources.pipelines,
                                      settings.shaders.shaderPrintLinesCS,
                                      renderer.m_shaderPrintLinesPipeline },
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                      passResources.pipelines,
                                      settings.shaders.shaderPrintGlyphsCS,
                                      renderer.m_shaderPrintGlyphsPipeline },
        };
        ShaderPrintCompositeParams composite{};
        composite.globals = printGlobals;
        composite.gShaderPrintOverlayTexture =
            addShaderPrintOverlayPasses(builder, printShaders, viewData.shaderPrint, printGlobals);
        FullscreenDraw compositeDraw = outputDraw;
        compositeDraw.pipeline = renderer.findOrRegisterOutputPipeline(
            outputNode->desc.format, outputNode->desc.flags, settings.shaders.shaderPrintCompositePS
        );
        compositeDraw.pixelShader = settings.shaders.shaderPrintCompositePS;
        static_cast<void>(addFullscreenPass(
            builder, "ShaderPrintComposite", compositeDraw, composite, output, RenderTargetLoadAction::Load
        ));
    }

    if (viewData.gpuMessages.isValid())
    {
        static_cast<void>(renderer.m_gpuMessaging.endFrame(builder, viewData.gpuMessages));
    }

    sceneTextures.sceneColor = output;

    // Last pass of the frame is added: scene extensions commit their per-frame bookkeeping.
    renderer.m_sceneExtensions.postRender(builder);
}

}   // namespace gp::renderer
