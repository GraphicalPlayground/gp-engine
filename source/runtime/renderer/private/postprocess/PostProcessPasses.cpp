// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file PostProcessPasses.cpp
/// @brief Post-processing stage: TAA resolve, async luminance histogram + eye adaptation, and 2-pass bloom.
///        Publishes `PostProcessData`.
/// @details Owns two cross-frame histories (TAA color, adapted exposure): each frame extracts the new one from the
///          graph and re-imports the previous one, rotated here before any pass reads it.

#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "execution/RDGHost.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Number of log2-luminance histogram bins (`GP_HISTOGRAM_BIN_COUNT`).
constexpr gp::UInt32 kHistogramBinCount = 256u;

/// @brief Minimum log2 luminance covered by the auto-exposure histogram.
constexpr gp::Float32 kHistogramMinLog2Lum = -8.0f;

/// @brief Log2 luminance range covered by the auto-exposure histogram (`[-8, +4]` EV).
constexpr gp::Float32 kHistogramLog2LumRange = 12.0f;

/// @brief `$Globals` of `TAA.hlsl`.
struct TAAGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 prevViewProjection[16];
    gp::Float32 params[4];
};

/// @brief `$Globals` of `LuminanceHistogram.hlsl`.
struct HistogramGlobals
{
    gp::Float32 params[4];
};

/// @brief `$Globals` of `AutoExposure.hlsl`.
struct AutoExposureGlobals
{
    gp::Float32 params0[4];
    gp::Float32 params1[4];
};

/// @brief `$Globals` of `Bloom.hlsl`.
struct BloomGlobals
{
    gp::Float32 params[4];
};

/// @brief Pass data of the TAA resolve pass.
struct TAAPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle currentColor{};
    RDGTextureHandle sceneDepth{};
    RDGTextureHandle velocity{};
    RDGTextureHandle historyColor{};
    RDGUAVHandle output{};
    TAAGlobals globals{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the histogram clear pass.
struct HistogramClearPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle histogram{};
};

/// @brief Pass data of the luminance histogram pass.
struct HistogramPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneColor{};
    RDGUAVHandle histogram{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the auto-exposure reduction & adaptation pass.
struct AutoExposurePassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGSRVHandle histogram{};
    RDGSRVHandle prevExposure{};
    RDGUAVHandle outputExposure{};
    AutoExposureGlobals globals{};
};

/// @brief Pass data of each bloom pass (downsample and upsample).
struct BloomPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle source{};
    RDGUAVHandle output{};
    BloomGlobals globals{};
    gp::UInt32 outWidth{ 0u };
    gp::UInt32 outHeight{ 0u };
};

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addPostProcessPasses(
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
    const bool useCameraJitter = viewData.useCameraJitter;
    const gp::Float32(&unjitteredInvVP)[16] = viewData.unjitteredInvViewProj;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;

    const SceneTextures& sceneTextures = builder.getBlackboard().get<SceneTextures>();
    const RDGTextureHandle sceneDepth = sceneTextures.sceneDepth;
    const RDGTextureHandle velocityBuffer = sceneTextures.velocity;
    const RDGTextureHandle sceneColorHDR = builder.getBlackboard().get<LightingData>().sceneColorHDR;

    // Rotate the TAA and exposure histories extracted by the previous executed frame; drop TAA's on resize.
    if (renderer.m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& pool = renderer.m_host->getResourcePool();
        if (renderer.m_pendingTaaHistory.isValid())
        {
            if (renderer.m_taaHistory.isValid() && renderer.m_taaHistory != renderer.m_pendingTaaHistory)
            {
                static_cast<void>(pool.releaseExtractedTexture(renderer.m_taaHistory));
            }
            renderer.m_taaHistory = renderer.m_pendingTaaHistory;
            renderer.m_pendingTaaHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (renderer.m_taaHistory.isValid() &&
            (renderer.m_taaHistoryWidth != width || renderer.m_taaHistoryHeight != height))
        {
            static_cast<void>(pool.releaseExtractedTexture(renderer.m_taaHistory));
            renderer.m_taaHistory = gp::rdg::RDGPooledTextureHandle{};
        }

        if (renderer.m_pendingExposureHistory.isValid())
        {
            if (renderer.m_exposureHistory.isValid() && renderer.m_exposureHistory != renderer.m_pendingExposureHistory)
            {
                static_cast<void>(pool.releaseExtractedBuffer(renderer.m_exposureHistory));
            }
            renderer.m_exposureHistory = renderer.m_pendingExposureHistory;
            renderer.m_pendingExposureHistory = gp::rdg::RDGPooledBufferHandle{};
        }
    }

    const RDGTextureHandle sceneColorTAA = builder.createTexture(
        "SceneColorTAA",
        makeTargetDesc("SceneColorTAA", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );
    renderer.m_taaHistoryWidth = width;
    renderer.m_taaHistoryHeight = height;
    builder.queueTextureExtraction(sceneColorTAA, &renderer.m_pendingTaaHistory, ResourceAccess::SRVCompute);

    RDGTextureHandle taaHistoryPrev{};
    bool hasValidTaaHistory = false;
    if (renderer.m_host != nullptr && renderer.m_taaHistory.isValid())
    {
        gp::rhi::resource::Texture* const prevTexture =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_taaHistory);
        if (prevTexture != nullptr)
        {
            taaHistoryPrev = builder.importExternalTexture(
                "TAAHistoryPrev", prevTexture, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidTaaHistory = taaHistoryPrev.isValid();
        }
    }

    const RDGBufferHandle luminanceHistogram = builder.createBuffer(
        "LuminanceHistogram",
        gp::rhi::resource::BufferCreateDesc::create(
            "LuminanceHistogram",
            kHistogramBinCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );

    const RDGBufferHandle exposureBuffer = builder.createBuffer(
        "ExposureBuffer",
        gp::rhi::resource::BufferCreateDesc::create(
            "ExposureBuffer",
            2u * static_cast<gp::UInt32>(sizeof(gp::Float32)),
            static_cast<gp::UInt32>(sizeof(gp::Float32)),
            kStructuredRW
        )
    );
    builder.queueBufferExtraction(exposureBuffer, &renderer.m_pendingExposureHistory, ResourceAccess::SRVCompute);

    RDGBufferHandle exposureHistoryPrev{};
    bool hasValidExposureHistory = false;
    if (renderer.m_host != nullptr && renderer.m_exposureHistory.isValid())
    {
        gp::rhi::resource::Buffer* const prevBuffer =
            renderer.m_host->getResourcePool().resolveBuffer(renderer.m_exposureHistory);
        if (prevBuffer != nullptr)
        {
            exposureHistoryPrev = builder.importExternalBuffer(
                "ExposureHistoryPrev", prevBuffer, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidExposureHistory = exposureHistoryPrev.isValid();
        }
    }
    if (!hasValidExposureHistory)
    {
        // Frame-0 dummy binding so `gPrevExposure` always has a valid descriptor; `uParams0.w = 0` ignores its
        // contents.
        exposureHistoryPrev = builder.createBuffer(
            "ExposureHistoryFallback",
            gp::rhi::resource::BufferCreateDesc::create(
                "ExposureHistoryFallback",
                2u * static_cast<gp::UInt32>(sizeof(gp::Float32)),
                static_cast<gp::UInt32>(sizeof(gp::Float32)),
                kStructuredRW
            )
        );
    }

    const gp::UInt32 bloomQuarterW = (width >= 4u) ? (width / 4u) : 1u;
    const gp::UInt32 bloomQuarterH = (height >= 4u) ? (height / 4u) : 1u;
    const gp::UInt32 bloomHalfW = (width >= 2u) ? (width / 2u) : 1u;
    const gp::UInt32 bloomHalfH = (height >= 2u) ? (height / 2u) : 1u;
    const RDGTextureHandle bloomQuarter = builder.createTexture(
        "BloomQuarter",
        makeTargetDesc("BloomQuarter", bloomQuarterW, bloomQuarterH, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );
    const RDGTextureHandle bloomHalf = builder.createTexture(
        "BloomHalf",
        makeTargetDesc("BloomHalf", bloomHalfW, bloomHalfH, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );

    // Wave 5: Temporal Anti-Aliasing (TAA) -> Extracted History
    static_cast<void>(builder.addPass<TAAPassData>(
        "TAA",
        RDGPassFlags::Compute,
        [&renderer,
         &passResources,
         shadedView,
         &unjitteredInvVP,
         &prevUnjitteredVP,
         useCameraJitter,
         sceneColorHDR,
         sceneDepth,
         velocityBuffer,
         taaHistoryPrev,
         hasValidTaaHistory,
         sceneColorTAA,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, TAAPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorHDR, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(velocityBuffer, ResourceAccess::SRVCompute));
        if (hasValidTaaHistory)
        {
            static_cast<void>(passBuilder.readTexture(taaHistoryPrev, ResourceAccess::SRVCompute));
        }
        static_cast<void>(passBuilder.writeTexture(sceneColorTAA, ResourceAccess::UAVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_taaPipeline;
        passData.computeShader = settings.shaders.taaCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.currentColor = sceneColorHDR;
        passData.sceneDepth = sceneDepth;
        passData.velocity = velocityBuffer;
        passData.historyColor = hasValidTaaHistory ? taaHistoryPrev : sceneColorHDR;
        passData.output = passBuilder.createUAV(sceneColorTAA, makeTexture2DUAVDesc());
        // Use unjittered inverse VP for sky reprojection so a static camera produces exact zero sky velocity.
        gp::memory::copyMemory(
            passData.globals.inverseViewProjection, unjitteredInvVP, sizeof(passData.globals.inverseViewProjection)
        );
        gp::memory::copyMemory(
            passData.globals.prevViewProjection, prevUnjitteredVP, sizeof(passData.globals.prevViewProjection)
        );
        passData.globals.params[0] = static_cast<gp::Float32>(width);
        passData.globals.params[1] = static_cast<gp::Float32>(height);
        passData.globals.params[2] = 0.1f;
        passData.globals.params[3] =
            (useCameraJitter && hasValidTaaHistory && shadedView != nullptr && shadedView->hasPrevViewProjection)
                ? 1.0f
                : 0.0f;
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const TAAPassData& passData) -> void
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

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.currentColor));
        params.setShaderTexture(2u, ctx.resources.getTexture(passData.sceneDepth));
        params.setShaderTexture(3u, ctx.resources.getTexture(passData.velocity));
        params.setShaderTexture(4u, ctx.resources.getTexture(passData.historyColor));
        params.setShaderSampler(5u, passData.linearClampSampler);
        params.setUAVParameter(6u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(passData.width, 8u), getGroupCount(passData.height, 8u), 1u);
    }
    ));

    // 7. Wave 6-8: Auto-Exposure Histogram (Async Compute) || Bloom (Graphics Compute)
    static_cast<void>(builder.addPass<HistogramClearPassData>(
        "LuminanceHistogramClear",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, luminanceHistogram, &settings](
            RDGPassBuilder& passBuilder, HistogramClearPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(luminanceHistogram, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_histogramClearPipeline;
        passData.computeShader = settings.shaders.histogramClearCS;
        passData.histogram = passBuilder.createUAV(
            luminanceHistogram,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
    },
        [](const RDGPassExecutionContext& ctx, const HistogramClearPassData& passData) -> void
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
        params.setUAVParameter(0u, ctx.resources.getUAV(passData.histogram));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    ));

    static_cast<void>(builder.addPass<HistogramPassData>(
        "LuminanceHistogram",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, sceneColorTAA, luminanceHistogram, width, height, &settings](
            RDGPassBuilder& passBuilder, HistogramPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorTAA, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(luminanceHistogram, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_histogramPipeline;
        passData.computeShader = settings.shaders.histogramCS;
        passData.sceneColor = sceneColorTAA;
        passData.histogram = passBuilder.createUAV(
            luminanceHistogram,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const HistogramPassData& passData) -> void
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

        HistogramGlobals globals{};
        globals.params[0] = static_cast<gp::Float32>(passData.width);
        globals.params[1] = static_cast<gp::Float32>(passData.height);
        globals.params[2] = kHistogramMinLog2Lum;
        globals.params[3] = 1.0f / kHistogramLog2LumRange;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneColor));
        params.setUAVParameter(2u, ctx.resources.getUAV(passData.histogram));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getTileCount(passData.width), getTileCount(passData.height), 1u);
    }
    ));

    static_cast<void>(builder.addPass<AutoExposurePassData>(
        "AutoExposure",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         luminanceHistogram,
         exposureHistoryPrev,
         hasValidExposureHistory,
         exposureBuffer,
         &settings](RDGPassBuilder& passBuilder, AutoExposurePassData& passData) -> void
    {
        static_cast<void>(passBuilder.readBuffer(luminanceHistogram, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(exposureHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(exposureBuffer, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_autoExposurePipeline;
        passData.computeShader = settings.shaders.autoExposureCS;
        passData.histogram = passBuilder.createSRV(
            luminanceHistogram,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        passData.prevExposure = passBuilder.createSRV(
            exposureHistoryPrev, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
        );
        passData.outputExposure = passBuilder.createUAV(
            exposureBuffer, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
        );
        const gp::Float32 dt = (shadedView != nullptr) ? shadedView->deltaTime : (1.0f / 60.0f);
        passData.globals.params0[0] = kHistogramMinLog2Lum;
        passData.globals.params0[1] = kHistogramLog2LumRange;
        passData.globals.params0[2] = dt * settings.autoExposureSpeed;
        passData.globals.params0[3] = hasValidExposureHistory ? 1.0f : 0.0f;
        passData.globals.params1[0] = settings.autoExposureMinLuminance;
        passData.globals.params1[1] = settings.autoExposureMaxLuminance;
        passData.globals.params1[2] = 0.18f;
        passData.globals.params1[3] = 0.0f;
    },
        [](const RDGPassExecutionContext& ctx, const AutoExposurePassData& passData) -> void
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
        params.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.histogram));
        params.setShaderResourceViewParameter(2u, ctx.resources.getSRV(passData.prevExposure));
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.outputExposure));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    ));

    static_cast<void>(builder.addPass<BloomPassData>(
        "BloomDownsample",
        RDGPassFlags::Compute,
        [&renderer, &passResources, shadedView, sceneColorTAA, bloomQuarter, bloomQuarterW, bloomQuarterH, &settings](
            RDGPassBuilder& passBuilder, BloomPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorTAA, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(bloomQuarter, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_bloomDownsamplePipeline;
        passData.computeShader = settings.shaders.bloomDownsampleCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.source = sceneColorTAA;
        passData.output = passBuilder.createUAV(bloomQuarter, makeTexture2DUAVDesc());
        passData.globals.params[0] = static_cast<gp::Float32>(bloomQuarterW);
        passData.globals.params[1] = static_cast<gp::Float32>(bloomQuarterH);
        passData.globals.params[2] = settings.bloomThreshold;
        passData.globals.params[3] = 0.5f;
        passData.outWidth = bloomQuarterW;
        passData.outHeight = bloomQuarterH;
    },
        [](const RDGPassExecutionContext& ctx, const BloomPassData& passData) -> void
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
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.source));
        params.setShaderSampler(2u, passData.linearClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.outWidth, 8u), getGroupCount(passData.outHeight, 8u), 1u
        );
    }
    ));

    static_cast<void>(builder.addPass<BloomPassData>(
        "BloomUpsample",
        RDGPassFlags::Compute,
        [&renderer, &passResources, shadedView, bloomQuarter, bloomHalf, bloomHalfW, bloomHalfH, &settings](
            RDGPassBuilder& passBuilder, BloomPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(bloomQuarter, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(bloomHalf, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_bloomUpsamplePipeline;
        passData.computeShader = settings.shaders.bloomUpsampleCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.source = bloomQuarter;
        passData.output = passBuilder.createUAV(bloomHalf, makeTexture2DUAVDesc());
        passData.globals.params[0] = static_cast<gp::Float32>(bloomHalfW);
        passData.globals.params[1] = static_cast<gp::Float32>(bloomHalfH);
        passData.globals.params[2] = 1.5f;
        passData.globals.params[3] = 0.0f;
        passData.outWidth = bloomHalfW;
        passData.outHeight = bloomHalfH;
    },
        [](const RDGPassExecutionContext& ctx, const BloomPassData& passData) -> void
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
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.source));
        params.setShaderSampler(2u, passData.linearClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.outWidth, 8u), getGroupCount(passData.outHeight, 8u), 1u
        );
    }
    ));

    PostProcessData& post = builder.getBlackboard().create<PostProcessData>();
    post.sceneColorTAA = sceneColorTAA;
    post.bloomHalf = bloomHalf;
    post.exposureBuffer = exposureBuffer;
}

}   // namespace gp::renderer
