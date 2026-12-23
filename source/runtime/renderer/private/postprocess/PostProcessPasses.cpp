// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file PostProcessPasses.cpp
/// @brief Post-processing stage: TAA resolve, then on the async queue luminance histogram + eye adaptation,
///        the local exposure grid, and bloom. Publishes `PostProcessData`.
/// @details Owns two cross-frame histories (TAA color, adapted exposure): each frame extracts the new one from the
///          graph and re-imports the previous one, rotated here before any pass reads it.

#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"   // IWYU pragma: keep
#include "deferred/ClearingComputePass.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "maths/vector/Vector4.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"          // IWYU pragma: keep
#include "postprocess/FftBloom.hpp"
#include "postprocess/LocalExposure.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"   // IWYU pragma: keep
#include "shaders/ComputeShader.hpp"           // IWYU pragma: keep
#include "shaders/RDGShaderBindingTable.hpp"   // IWYU pragma: keep
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"         // IWYU pragma: keep
#include "shaders/RuntimeShaderRegistry.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"        // IWYU pragma: keep
#include "transfer/RDGClearPasses.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Number of log2-luminance histogram bins (`GP_HISTOGRAM_BIN_COUNT`).
constexpr gp::UInt32 kHistogramBinCount = 256u;

/// @brief Minimum log2 luminance covered by the auto-exposure histogram.
constexpr gp::Float32 kHistogramMinLog2Lum = -16.0f;

/// @brief Log2 luminance range covered by the auto-exposure histogram: starlight to the sun on snow, 0.14 stops a bin.
constexpr gp::Float32 kHistogramLog2LumRange = 36.0f;

/// @brief `Float32` elements of `ExposureBuffer`.
constexpr gp::UInt32 kExposureFloatCount = static_cast<gp::UInt32>(sizeof(ExposureData) / sizeof(gp::Float32));

/// @brief Exposure value whose multiplier is 1 (`log2(1 / 1.2)`): the exposure without metering or a camera.
constexpr gp::Float32 kUnitExposureEV100 = -0.26303440583f;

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
    gp::Float32 preExposure[4];
};

/// @brief `$Globals` of `AutoExposure.hlsl`.
struct AutoExposureGlobals
{
    gp::Float32 params0[4];
    gp::Float32 params1[4];
    gp::Float32 params2[4];
};

/// @brief Brightest value one pixel feeds into bloom, as a multiple of display white.
/// @note Mirrors `kMaxWhites` in `Bloom.hlsl`.
constexpr gp::Float32 kBloomMaxWhites = 64.0f;

/// @brief Bloom levels, from half to 1/64 of the resolution.
constexpr gp::UInt32 kBloomLevelCount = 6u;

/// @brief Share of each wider level in the blend with the sharper one.
constexpr gp::Float32 kBloomSpread = 0.7f;

/// @brief `$Globals` of `Bloom.hlsl`.
struct BloomGlobals
{
    gp::Float32 params[4];
};

/// @brief Shader parameters of `TAA.hlsl`.
GP_BEGIN_SHADER_PARAMS(TAAParams)
GP_CONSTANTS(TAAGlobals, globals)
GP_TEXTURE(gCurrentColor)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gVelocity)
GP_TEXTURE(gHistoryColor)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gOutputColor)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `LuminanceHistogram.hlsl`.
GP_BEGIN_SHADER_PARAMS(HistogramParams)
GP_CONSTANTS(HistogramGlobals, globals)
GP_TEXTURE(gSceneColor)
GP_UAV_BUFFER(gHistogram)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AutoExposure.hlsl`.
GP_BEGIN_SHADER_PARAMS(AutoExposureParams)
GP_CONSTANTS(AutoExposureGlobals, globals)
GP_SRV_BUFFER(gHistogram)
GP_SRV_BUFFER(gPrevExposure)
GP_UAV_BUFFER(gExposureOut)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `Bloom.hlsl` (downsample and upsample entry points).
GP_BEGIN_SHADER_PARAMS(BloomParams)
GP_CONSTANTS(BloomGlobals, globals)
GP_TEXTURE(gSource)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gOutput)
GP_TEXTURE(gDetail)
GP_END_SHADER_PARAMS()

/// @brief The downsampled levels of the scene color.
struct BloomChain
{
    RDGTextureHandle levels[kBloomLevelCount]{};
    gp::UInt32 widths[kBloomLevelCount]{};
    gp::UInt32 heights[kBloomLevelCount]{};
};

/// @brief Adds the downsample passes of the first `levelCount` levels.
/// @param[in,out] builder Frame graph builder.
/// @param[in] sceneColor Pre-exposed color.
/// @param[in] width Width of `sceneColor`.
/// @param[in] height Height of `sceneColor`.
/// @param[in] maxValue Brightest stored value a pixel feeds in.
/// @param[in] levelCount Levels to build.
/// @param[in] hasView False records no dispatch and keeps the graph edges.
/// @param[in] sampler Linear clamp sampler.
/// @param[in] shader `Bloom.hlsl` `downsampleCS`.
/// @return The levels.
[[nodiscard]] BloomChain addBloomDownsample(
    gp::rdg::RDGBuilder& builder,
    const RDGTextureHandle sceneColor,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::Float32 maxValue,
    const gp::UInt32 levelCount,
    const bool hasView,
    gp::rhi::pipeline::SamplerState* const sampler,
    const gp::rdg::RDGComputeShader& shader
) noexcept
{
    constexpr const char* kNames[kBloomLevelCount] = { "BloomDown0", "BloomDown1", "BloomDown2",
                                                       "BloomDown3", "BloomDown4", "BloomDown5" };
    BloomChain chain{};
    RDGTextureHandle source = sceneColor;
    for (gp::UInt32 level = 0u; level < levelCount; ++level)
    {
        const gp::UInt32 levelWidth = gp::math::max(width >> (level + 1u), 1u);
        const gp::UInt32 levelHeight = gp::math::max(height >> (level + 1u), 1u);
        const RDGTextureHandle target = builder.createTexture(
            kNames[level],
            makeTargetDesc(kNames[level], levelWidth, levelHeight, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
        );
        BloomParams params{};
        params.globals.params[0] = static_cast<gp::Float32>(levelWidth);
        params.globals.params[1] = static_cast<gp::Float32>(levelHeight);
        params.globals.params[2] = (level == 0u) ? 1.0f : 0.0f;
        params.globals.params[3] = maxValue;
        params.gSource = source;
        params.gLinearClampSampler = sampler;
        params.gOutput = builder.createUAV(target, makeTexture2DUAVDesc());
        params.gDetail = source;   // Not read by the downsample.
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "BloomDownsample",
            params,
            shader,
            gp::rdg::RDGGroupCount{ hasView ? getGroupCount(levelWidth, 8u) : 0u, getGroupCount(levelHeight, 8u), 1u },
            RDGPassFlags::AsyncCompute
        ));
        chain.levels[level] = target;
        chain.widths[level] = levelWidth;
        chain.heights[level] = levelHeight;
        source = target;
    }
    return chain;
}

/// @brief Adds the upsample passes that blend every level of a full chain.
/// @param[in,out] builder Frame graph builder.
/// @param[in] chain All `kBloomLevelCount` levels.
/// @param[in] hasView False records no dispatch and keeps the graph edges.
/// @param[in] sampler Linear clamp sampler.
/// @param[in] shader `Bloom.hlsl` `upsampleCS`.
/// @return The blurred color, at half resolution.
[[nodiscard]] RDGTextureHandle addBloomUpsample(
    gp::rdg::RDGBuilder& builder,
    const BloomChain& chain,
    const bool hasView,
    gp::rhi::pipeline::SamplerState* const sampler,
    const gp::rdg::RDGComputeShader& shader
) noexcept
{
    constexpr const char* kNames[kBloomLevelCount - 1u] = {
        "BloomUp0", "BloomUp1", "BloomUp2", "BloomUp3", "BloomUp4"
    };
    RDGTextureHandle blurred = chain.levels[kBloomLevelCount - 1u];
    for (gp::UInt32 level = kBloomLevelCount - 1u; level-- > 0u;)
    {
        const gp::UInt32 levelWidth = chain.widths[level];
        const gp::UInt32 levelHeight = chain.heights[level];
        const RDGTextureHandle target = builder.createTexture(
            kNames[level],
            makeTargetDesc(kNames[level], levelWidth, levelHeight, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
        );
        BloomParams params{};
        params.globals.params[0] = static_cast<gp::Float32>(levelWidth);
        params.globals.params[1] = static_cast<gp::Float32>(levelHeight);
        params.globals.params[2] = kBloomSpread;
        params.gSource = blurred;
        params.gLinearClampSampler = sampler;
        params.gOutput = builder.createUAV(target, makeTexture2DUAVDesc());
        params.gDetail = chain.levels[level];
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "BloomUpsample",
            params,
            shader,
            gp::rdg::RDGGroupCount{ hasView ? getGroupCount(levelWidth, 8u) : 0u, getGroupCount(levelHeight, 8u), 1u },
            RDGPassFlags::AsyncCompute
        ));
        blurred = target;
    }
    return blurred;
}

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addPostProcessPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "PostProcess");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const bool useCameraJitter = viewData.useCameraJitter;
    const math::Matrix4x4F& unjitteredInvVP = viewData.unjitteredInvViewProj;
    const math::Matrix4x4F& prevUnjitteredVP = viewData.prevUnjitteredViewProj;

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
            static_cast<gp::UInt32>(sizeof(ExposureData)),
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
                static_cast<gp::UInt32>(sizeof(ExposureData)),
                static_cast<gp::UInt32>(sizeof(gp::Float32)),
                kStructuredRW
            )
        );
    }

    // Wave 5: Temporal Anti-Aliasing (TAA) -> Extracted History
    {
        TAAParams taa{};
        // Use unjittered inverse VP for sky reprojection so a static camera produces exact zero sky velocity.
        rendercore::toGpuColumnMajor(unjitteredInvVP, taa.globals.inverseViewProjection);
        rendercore::toGpuColumnMajor(prevUnjitteredVP, taa.globals.prevViewProjection);
        taa.globals.params[0] = static_cast<gp::Float32>(width);
        taa.globals.params[1] = static_cast<gp::Float32>(height);
        taa.globals.params[2] = 0.1f;
        taa.globals.params[3] =
            (useCameraJitter && hasValidTaaHistory && shadedView != nullptr && shadedView->hasPrevViewProjection)
                ? viewData.preExposure / viewData.prevPreExposure
                : 0.0f;
        taa.gCurrentColor = sceneColorHDR;
        taa.gSceneDepth = sceneDepth;
        taa.gVelocity = velocityBuffer;
        taa.gHistoryColor = hasValidTaaHistory ? taaHistoryPrev : sceneColorHDR;
        taa.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        taa.gOutputColor = builder.createUAV(sceneColorTAA, makeTexture2DUAVDesc());
        const gp::rdg::RDGComputeShader taaShader{
            passResources.shaders, passResources.pipelines, settings.shaders.taaCS, renderer.m_taaPipeline
        };
        const gp::rdg::RDGGroupCount taaGroups{ (shadedView != nullptr) ? getGroupCount(width, 8u) : 0u,
                                                getGroupCount(height, 8u),
                                                1u };
        static_cast<void>(addClearingComputePass(builder, "TAA", taa, taaShader, taaGroups, &TAAParams::gOutputColor));
    }

    // Everything after TAA runs on the async compute queue; `Tonemap` joins it.
    static_cast<void>(gp::rdg::addClearUavPass(builder, luminanceHistogram, 0u, RDGPassFlags::AsyncCompute));
    // No view: the edges stay declared and the empty dispatches record nothing.
    const bool hasView = shadedView != nullptr;
    {
        HistogramParams histogram{};
        histogram.globals.params[0] = static_cast<gp::Float32>(width);
        histogram.globals.params[1] = static_cast<gp::Float32>(height);
        histogram.globals.params[2] = kHistogramMinLog2Lum;
        histogram.globals.params[3] = 1.0f / kHistogramLog2LumRange;
        histogram.globals.preExposure[0] = 1.0f / viewData.preExposure;
        histogram.gSceneColor = sceneColorTAA;
        histogram.gHistogram = builder.createUAV(
            luminanceHistogram,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        const gp::rdg::RDGComputeShader histogramShader{
            passResources.shaders, passResources.pipelines, settings.shaders.histogramCS, renderer.m_histogramPipeline
        };
        const gp::rdg::RDGGroupCount histogramGroups{ hasView ? getTileCount(width) : 0u, getTileCount(height), 1u };
        static_cast<void>(gp::rdg::addComputePass(
            builder, "LuminanceHistogram", histogram, histogramShader, histogramGroups, RDGPassFlags::AsyncCompute
        ));
    }
    {
        AutoExposureParams exposure{};
        const gp::Float32 dt = hasView ? shadedView->deltaTime : (1.0f / 60.0f);
        exposure.globals.params0[0] = kHistogramMinLog2Lum;
        exposure.globals.params0[1] = kHistogramLog2LumRange;
        exposure.globals.params0[2] = dt * settings.autoExposureSpeed;
        exposure.globals.params0[3] = hasValidExposureHistory ? 1.0f : 0.0f;
        exposure.globals.params1[0] = settings.autoExposureMinEV100;
        exposure.globals.params1[1] = gp::math::max(settings.autoExposureMaxEV100, settings.autoExposureMinEV100);
        exposure.globals.params1[2] = gp::math::max(settings.exposure, 0.0f);
        exposure.globals.params1[3] = viewData.preExposure;
        const bool isManual = hasView && shadedView->exposureMode == ExposureMode::Manual;
        exposure.globals.params2[0] = isManual ? shadedView->manualEV100 : kUnitExposureEV100;
        exposure.globals.params2[1] = (isManual || !settings.enableAutoExposure) ? 1.0f : 0.0f;
        exposure.gHistogram = builder.createSRV(
            luminanceHistogram,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        exposure.gPrevExposure = builder.createSRV(
            exposureHistoryPrev,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), kExposureFloatCount)
        );
        exposure.gExposureOut = builder.createUAV(
            exposureBuffer,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), kExposureFloatCount)
        );
        const gp::rdg::RDGComputeShader exposureShader{ passResources.shaders,
                                                        passResources.pipelines,
                                                        settings.shaders.autoExposureCS,
                                                        renderer.m_autoExposurePipeline };
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "AutoExposure",
            exposure,
            exposureShader,
            gp::rdg::RDGGroupCount{ hasView ? 1u : 0u, 1u, 1u },
            RDGPassFlags::AsyncCompute
        ));
        if (hasView)
        {
            if (!renderer.m_exposureReadback.isValid())
            {
                static_cast<void>(renderer.m_exposureReadback.initialize(gp::Name("ExposureReadback")));
            }
            if (renderer.m_exposureReadback.isValid())
            {
                static_cast<void>(renderer.m_exposureReadback.enqueue(builder, exposureBuffer));
            }
        }
    }

    // Stored color to exposed color, with the exposure last read back: the passes below only need the right range.
    const gp::Float32 exposedScale = viewData.lastExposureScale / viewData.preExposure;

    LocalExposureInputs localExposure{};
    localExposure.sceneColor = sceneColorTAA;
    localExposure.width = width;
    localExposure.height = height;
    localExposure.exposedScale = exposedScale;
    localExposure.isActive = hasView && settings.enableLocalExposure;
    localExposure.buildShader = gp::rdg::RDGComputeShader{ passResources.shaders,
                                                           passResources.pipelines,
                                                           settings.shaders.localExposureBuildCS,
                                                           renderer.m_localExposureBuildPipeline };
    localExposure.blurShader = gp::rdg::RDGComputeShader{ passResources.shaders,
                                                          passResources.pipelines,
                                                          settings.shaders.localExposureBlurCS,
                                                          renderer.m_localExposureBlurPipeline };
    const RDGTextureHandle localExposureGrid = addLocalExposurePasses(builder, localExposure);

    RDGTextureHandle bloom = sceneColorTAA;
    if (settings.enableBloom)
    {
        const gp::rdg::RDGComputeShader downsampleShader{ passResources.shaders,
                                                          passResources.pipelines,
                                                          settings.shaders.bloomDownsampleCS,
                                                          renderer.m_bloomDownsamplePipeline };
        // The transform takes the sharpest level that fits.
        gp::UInt32 fftLevel = 1u;
        while (fftLevel < kBloomLevelCount - 1u &&
               gp::math::max(width >> (fftLevel + 1u), height >> (fftLevel + 1u)) > kFftBloomMaxImageSize)
        {
            ++fftLevel;
        }
        const bool usesFft = settings.enableFftBloom && hasView;
        const BloomChain chain = addBloomDownsample(
            builder,
            sceneColorTAA,
            width,
            height,
            gp::math::min(kBloomMaxWhites / exposedScale, 65504.0f),
            usesFft ? fftLevel + 1u : kBloomLevelCount,
            hasView,
            renderer.m_clampLinearSampler.get(),
            downsampleShader
        );
        if (usesFft)
        {
            FftBloomInputs fft{};
            fft.image = chain.levels[fftLevel];
            fft.width = chain.widths[fftLevel];
            fft.height = chain.heights[fftLevel];
            fft.sampler = renderer.m_clampLinearSampler.get();
            fft.kernelShader = gp::rdg::RDGComputeShader{ passResources.shaders,
                                                          passResources.pipelines,
                                                          settings.shaders.fftBloomKernelCS,
                                                          renderer.m_fftBloomKernelPipeline };
            fft.spectrumShader = gp::rdg::RDGComputeShader{ passResources.shaders,
                                                            passResources.pipelines,
                                                            settings.shaders.fftBloomSpectrumCS,
                                                            renderer.m_fftBloomSpectrumPipeline };
            fft.resolveShader = gp::rdg::RDGComputeShader{ passResources.shaders,
                                                           passResources.pipelines,
                                                           settings.shaders.fftBloomResolveCS,
                                                           renderer.m_fftBloomResolvePipeline };
            const RDGTextureHandle convolved = addFftBloomPasses(builder, renderer.m_fftBloomKernel, fft);
            bloom = convolved.isValid() ? convolved : chain.levels[fftLevel];
        }
        else
        {
            const gp::rdg::RDGComputeShader upsampleShader{ passResources.shaders,
                                                            passResources.pipelines,
                                                            settings.shaders.bloomUpsampleCS,
                                                            renderer.m_bloomUpsamplePipeline };
            bloom = addBloomUpsample(builder, chain, hasView, renderer.m_clampLinearSampler.get(), upsampleShader);
        }
    }

    PostProcessData& post = builder.getBlackboard().create<PostProcessData>();
    post.sceneColorTAA = sceneColorTAA;
    post.bloom = bloom;
    post.localExposureGrid = localExposureGrid;
    post.exposureBuffer = exposureBuffer;
}

}   // namespace gp::renderer
