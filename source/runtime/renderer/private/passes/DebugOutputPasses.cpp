// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file DebugOutputPasses.cpp
/// @brief Output stage: exactly one fullscreen pass writes the frame's output target. It is `DebugTextureInspect` when
///        an RDG texture is picked, `BufferVisualization` when a debug view is on, and `Tonemap` otherwise.
/// @details Runs last because it reads every other contract (and may inspect any texture by name). The target is
///          `SceneViewOutput::colorTarget`, else the backbuffer, else (headless) a transient `SceneColorLDR` kept alive
///          with `NeverCull`. It completes `SceneTextures::sceneColor` for callbacks registered after the renderer.

#include "commands/CommandList.hpp"
#include "core/ClearValueBinding.hpp"
#include "DeferredRendererInternal.hpp"
#include "RDGBuilder.hpp"
#include "RDGResourceResolver.hpp"
#include "resources/GeometryPagePool.hpp"
#include "resources/GeometryPool.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "VisibilityBuffer.hpp"
#include <cstring>

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `Tonemap.hlsl`.
struct TonemapGlobals
{
    gp::Float32 params[4];
    gp::Float32 postParams[4];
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
};

/// @brief `$Globals` of `DebugInspect.hlsl`.
struct DebugInspectGlobals
{
    gp::Float32 params[4];
};

/// @brief Pass data of the buffer visualization pass.
struct BufferVisualizationPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle textures[5]{};
    RDGSRVHandle lightGrid{};
    RDGTextureHandle ssao{};
    RDGTextureHandle velocity{};
    RDGTextureHandle bloom{};
    RDGTextureHandle shadowCascades[DeferredRenderer::kShadowCascadeCount]{};
    RDGTextureHandle visibilityBuffer{};
    RDGSRVHandle visibleClusters{};
    RDGSRVHandle clusterPageFixups{};
    RDGSRVHandle pageResidencyTable{};
    BufferVisualizationGlobals globals{};
};

/// @brief Pass data of the tonemap pass.
struct TonemapPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle sceneColorHDR{};
    RDGTextureHandle bloom{};
    RDGSRVHandle exposure{};
    TonemapGlobals globals{};
    gp::UInt32 outputWidth{ 0u };
    gp::UInt32 outputHeight{ 0u };
};

/// @brief Pass data of the live RDG texture inspector pass.
struct DebugInspectPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle inspectTexture{};
    DebugInspectGlobals globals{};
    gp::UInt32 outputWidth{ 0u };
    gp::UInt32 outputHeight{ 0u };
};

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
    const gp::Float32(&invJitteredVP)[16] = viewData.invJitteredViewProj;
    const gp::Float32(&cascadeVP)[kShadowCascadeCount][16] = viewData.cascadeViewProj;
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
    const RDGBufferHandle lightGrid = lighting.lightGrid;
    const RDGTextureHandle ssaoBlurred = lighting.ssao;
    const gp::UInt32 gridElementCount = lighting.lightGridElementCount;

    const PostProcessData& post = builder.getBlackboard().get<PostProcessData>();
    const RDGTextureHandle sceneColorTAA = post.sceneColorTAA;
    const RDGTextureHandle bloomHalf = post.bloomHalf;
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

    TonemapPassData tonemapData{};
    tonemapData.resources = passResources;
    tonemapData.sceneColorHDR = sceneColorTAA;
    tonemapData.bloom = bloomHalf;
    tonemapData.pixelShader = settings.shaders.tonemapPS;
    tonemapData.linearClampSampler = renderer.m_clampLinearSampler.get();

    RDGTextureHandle debugInspectTarget{};
    gp::Float32 debugInspectMode = 0.0f;
    if (hasDebugInspectRequest)
    {
        const RDGTextureHandle candidate = builder.findTextureByName(view->debugInspectTexture);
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
        tonemapData.pipeline = renderer.findOrRegisterOutputPipeline(outputDesc.format, outputDesc.flags, outputShader);
        tonemapData.outputWidth = static_cast<gp::UInt32>(outputDesc.extent.x);
        tonemapData.outputHeight = static_cast<gp::UInt32>(outputDesc.extent.y);
        const gp::Float32 outW =
            static_cast<gp::Float32>((tonemapData.outputWidth > 0u) ? tonemapData.outputWidth : 1u);
        const gp::Float32 outH =
            static_cast<gp::Float32>((tonemapData.outputHeight > 0u) ? tonemapData.outputHeight : 1u);
        tonemapData.globals.params[0] = static_cast<gp::Float32>(width) / outW;
        tonemapData.globals.params[1] = static_cast<gp::Float32>(height) / outH;
        tonemapData.globals.params[2] = settings.exposure;
        tonemapData.globals.params[3] =
            ((outputDesc.flags & TextureCreateFlags::SRGB) != TextureCreateFlags::None) ? 0.0f : 1.0f;
        tonemapData.globals.postParams[0] = settings.enableBloom ? settings.bloomIntensity : 0.0f;
        tonemapData.globals.postParams[1] = settings.enableAutoExposure ? 1.0f : 0.0f;
        tonemapData.globals.postParams[2] = 1.0f / outW;
        tonemapData.globals.postParams[3] = 1.0f / outH;
    }

    const bool writesEveryPixel = tonemapData.pipeline.isValid();
    if (isInspectingTexture && writesEveryPixel)
    {
        DebugInspectPassData inspectData{};
        inspectData.resources = passResources;
        inspectData.pipeline = tonemapData.pipeline;
        inspectData.pixelShader = settings.shaders.debugInspectPS;
        inspectData.pointClampSampler = renderer.m_clampPointSampler.get();
        inspectData.inspectTexture = debugInspectTarget;
        inspectData.outputWidth = tonemapData.outputWidth;
        inspectData.outputHeight = tonemapData.outputHeight;
        inspectData.globals.params[0] = tonemapData.globals.postParams[2];
        inspectData.globals.params[1] = tonemapData.globals.postParams[3];
        inspectData.globals.params[2] = debugInspectMode;
        inspectData.globals.params[3] = tonemapData.globals.params[3];

        static_cast<void>(builder.addPass<DebugInspectPassData>(
            "DebugTextureInspect",
            RDGPassFlags::Raster,
            [debugInspectTarget, output, &inspectData](RDGPassBuilder& passBuilder, DebugInspectPassData& passData)
                -> void
        {
            static_cast<void>(passBuilder.readTexture(debugInspectTarget, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, output, RenderTargetLoadAction::NoAction, RenderTargetStoreAction::Store
            ));
            passData = inspectData;
        },
            [](const RDGPassExecutionContext& ctx, const DebugInspectPassData& passData) -> void
        {
            gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
                passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
            gp::rhi::shader::PixelShader* const pixelShader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
            if (pipeline == nullptr || pixelShader == nullptr)
            {
                return;
            }

            ctx.cmdList.setViewport(
                0.0f,
                0.0f,
                0.0f,
                static_cast<gp::Float32>(passData.outputWidth),
                static_cast<gp::Float32>(passData.outputHeight),
                1.0f
            );
            ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
            params.setShaderTexture(1u, ctx.resources.getTexture(passData.inspectTexture));
            params.setShaderSampler(2u, passData.pointClampSampler);
            ctx.cmdList.setBatchedShaderParameters(pixelShader, params);
            ctx.cmdList.drawPrimitive(0u, 1u, 1u);
        }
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

        BufferVisualizationPassData visualizationData{};
        visualizationData.resources = passResources;
        visualizationData.pipeline = tonemapData.pipeline;
        visualizationData.pixelShader = settings.shaders.bufferVisualizationPS;
        visualizationData.linearClampSampler = renderer.m_clampLinearSampler.get();
        BufferVisualizationGlobals& globals = visualizationData.globals;
        std::memcpy(globals.inverseViewProjection, invJitteredVP, sizeof(globals.inverseViewProjection));
        std::memcpy(globals.cascadeViewProj, cascadeVP, sizeof(globals.cascadeViewProj));
        std::memcpy(globals.cascadeSplits, cascadeSplits, sizeof(globals.cascadeSplits));
        globals.shadowParams[0] = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
        globals.shadowParams[1] = 0.015f;
        globals.shadowParams[2] = 0.0005f;
        globals.shadowParams[3] = 0.0f;
        std::memcpy(globals.cameraPosition, view->cameraPosition, sizeof(globals.cameraPosition));
        globals.cameraPosition[3] = view->visualizationDepthRange;
        globals.params[0] = static_cast<gp::Float32>(tonemapData.outputWidth);
        globals.params[1] = static_cast<gp::Float32>(tonemapData.outputHeight);
        globals.params[2] = settings.exposure;
        globals.params[3] = tonemapData.globals.params[3];
        globals.mode[0] =
            static_cast<gp::UInt32>(view->visualization) - static_cast<gp::UInt32>(BufferVisualization::Overview);
        globals.mode[1] = getTileCount(width);
        globals.mode[2] = width;
        globals.mode[3] = height;
        static_cast<void>(builder.addPass<BufferVisualizationPassData>(
            "BufferVisualization",
            RDGPassFlags::Raster,
            [sceneColorTAA,
             visGbufferA,
             visGbufferB,
             visGbufferC,
             sceneDepth,
             lightGrid,
             ssaoBlurred,
             velocityBuffer,
             bloomHalf,
             &shadowCascades,
             gridElementCount,
             visBufferInput,
             &culling,
             output,
             &visualizationData](RDGPassBuilder& passBuilder, BufferVisualizationPassData& passData) -> void
        {
            passData = visualizationData;
            const RDGTextureHandle textures[5] = { sceneColorTAA, visGbufferA, visGbufferB, visGbufferC, sceneDepth };
            for (gp::UInt32 i = 0u; i < 5u; ++i)
            {
                static_cast<void>(passBuilder.readTexture(textures[i], ResourceAccess::SRVGraphicsPixel));
                passData.textures[i] = textures[i];
            }
            static_cast<void>(passBuilder.readBuffer(lightGrid, ResourceAccess::SRVGraphicsPixel));
            passData.lightGrid = passBuilder.createSRV(
                lightGrid, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
            );
            static_cast<void>(passBuilder.readTexture(ssaoBlurred, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readTexture(velocityBuffer, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readTexture(bloomHalf, ResourceAccess::SRVGraphicsPixel));
            passData.ssao = ssaoBlurred;
            passData.velocity = velocityBuffer;
            passData.bloom = bloomHalf;
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                static_cast<void>(passBuilder.readTexture(shadowCascades[c], ResourceAccess::SRVGraphicsPixel));
                passData.shadowCascades[c] = shadowCascades[c];
            }
            static_cast<void>(passBuilder.readTexture(visBufferInput, ResourceAccess::SRVGraphicsPixel));
            passData.visibilityBuffer = visBufferInput;
            static_cast<void>(passBuilder.readBuffer(culling.visibleClusters, ResourceAccess::SRVGraphicsPixel));
            passData.visibleClusters = passBuilder.createSRV(
                culling.visibleClusters,
                makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
            );
            if (culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid())
            {
                static_cast<void>(passBuilder.readBuffer(culling.clusterPageFixups, ResourceAccess::SRVGraphicsPixel));
                static_cast<void>(passBuilder.readBuffer(culling.pageResidencyTable, ResourceAccess::SRVGraphicsPixel));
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
            }
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, output, RenderTargetLoadAction::NoAction, RenderTargetStoreAction::Store
            ));
        },
            [](const RDGPassExecutionContext& ctx, const BufferVisualizationPassData& passData) -> void
        {
            gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
                passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
            gp::rhi::shader::PixelShader* const pixelShader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
            if (pipeline == nullptr || pixelShader == nullptr)
            {
                return;
            }

            ctx.cmdList.setViewport(0.0f, 0.0f, 0.0f, passData.globals.params[0], passData.globals.params[1], 1.0f);
            ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
            for (gp::UInt32 i = 0u; i < 5u; ++i)
            {
                params.setShaderTexture(1u + i, ctx.resources.getTexture(passData.textures[i]));
            }
            params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.lightGrid));
            params.setShaderTexture(7u, ctx.resources.getTexture(passData.ssao));
            params.setShaderTexture(8u, ctx.resources.getTexture(passData.velocity));
            params.setShaderTexture(9u, ctx.resources.getTexture(passData.bloom));
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                params.setShaderTexture(10u + c, ctx.resources.getTexture(passData.shadowCascades[c]));
            }
            params.setShaderSampler(14u, passData.linearClampSampler);
            params.setShaderTexture(15u, ctx.resources.getTexture(passData.visibilityBuffer));
            params.setShaderResourceViewParameter(16u, ctx.resources.getSRV(passData.visibleClusters));
            params.setShaderResourceViewParameter(17u, ctx.resources.getSRV(passData.clusterPageFixups));
            params.setShaderResourceViewParameter(18u, ctx.resources.getSRV(passData.pageResidencyTable));
            ctx.cmdList.setBatchedShaderParameters(pixelShader, params);
            ctx.cmdList.drawPrimitive(0u, 1u, 1u);
        }
        ));
    }
    else
    {
        static_cast<void>(builder.addPass<TonemapPassData>(
            "Tonemap",
            isHeadless ? RDGPassFlags::Raster | RDGPassFlags::NeverCull : RDGPassFlags::Raster,
            [sceneColorTAA, bloomHalf, exposureBuffer, output, writesEveryPixel, &tonemapData](
                RDGPassBuilder& passBuilder, TonemapPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.readTexture(sceneColorTAA, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readTexture(bloomHalf, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readBuffer(exposureBuffer, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.writeRenderTarget(
                0u,
                output,
                writesEveryPixel ? RenderTargetLoadAction::NoAction : RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::Store
            ));
            passData = tonemapData;
            passData.exposure = passBuilder.createSRV(
                exposureBuffer, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
            );
        },
            [](const RDGPassExecutionContext& ctx, const TonemapPassData& passData) -> void
        {
            if (!passData.pipeline.isValid())
            {
                return;
            }
            gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
                passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
            gp::rhi::shader::PixelShader* const pixelShader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
            if (pipeline == nullptr || pixelShader == nullptr)
            {
                return;
            }

            ctx.cmdList.setViewport(
                0.0f,
                0.0f,
                0.0f,
                static_cast<gp::Float32>(passData.outputWidth),
                static_cast<gp::Float32>(passData.outputHeight),
                1.0f
            );
            ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
            params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneColorHDR));
            params.setShaderTexture(2u, ctx.resources.getTexture(passData.bloom));
            params.setShaderSampler(3u, passData.linearClampSampler);
            params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.exposure));
            ctx.cmdList.setBatchedShaderParameters(pixelShader, params);
            ctx.cmdList.drawPrimitive(0u, 1u, 1u);
        }
        ));
    }

    sceneTextures.sceneColor = output;
}

}   // namespace gp::renderer
