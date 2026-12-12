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
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/Memory.hpp"   // IWYU pragma: keep
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shaders/ShaderParameters.hpp"   // IWYU pragma: keep
#include "transfer/RDGClearPasses.hpp"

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
GP_END_SHADER_PARAMS()

/// @brief Pass data of the TAA resolve pass.
struct TAAPassData
{
    TAAParams params{};
    gp::rdg::RDGComputeShader shader{};
    gp::rdg::RDGGroupCount groupCount{};
    bool hasView{ false };
};

/// @brief Adds the TAA resolve: a compute pass that clears its output to opaque black when it cannot dispatch.
/// @details Unlike `addComputePass()`, which leaves an undispatchable pass empty, TAA always produces the color every
///          later pass reads, so a missing view or shader still yields a defined image.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] params Shader parameters.
/// @param[in] shader Compute shader reference.
/// @param[in] groupCount Thread group grid.
/// @param[in] hasView False when no view is rendered this frame.
void addTAAPass(
    gp::rdg::RDGBuilder& builder,
    const TAAParams& params,
    const gp::rdg::RDGComputeShader& shader,
    const gp::rdg::RDGGroupCount groupCount,
    const bool hasView
) noexcept
{
    const gp::rdg::RDGShaderBindingTable* const bindings = gp::rdg::detail::findComputeBindings(shader);
    // Without a view the pass only clears its output, so the inputs it would bind may be null.
    const gp::rdg::RDGNullParameterPolicy nullPolicy =
        hasView ? gp::rdg::RDGNullParameterPolicy::Reject : gp::rdg::RDGNullParameterPolicy::Skip;
    static_cast<void>(builder.addPass<TAAPassData>(
        "TAA",
        RDGPassFlags::Compute,
        [&params, &shader, groupCount, hasView, bindings, nullPolicy](
            RDGPassBuilder& passBuilder, TAAPassData& passData
        ) -> void
    {
        passData.params = params;
        passData.shader = shader;
        passData.groupCount = groupCount;
        passData.hasView = hasView;
        static_cast<void>(passBuilder.declareShaderParameters(params, bindings, nullPolicy));
    },
        [](const RDGPassExecutionContext& ctx, const TAAPassData& passData) -> void
    {
        const gp::rdg::RDGComputeShader& shader = passData.shader;
        const bool canDispatch = passData.hasView &&
                                 shader.pipelines->resolveComputePipeline(shader.pipeline) != nullptr &&
                                 shader.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(shader.shader) != nullptr;
        if (!canDispatch)
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(passData.params.gOutputColor),
                gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
            );
            return;
        }
        gp::rdg::detail::executeComputePass(
            ctx, shader, passData.groupCount, TAAParams::getShaderParameterTable(), &passData.params
        );
    }
    ));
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
                ? 1.0f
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
        addTAAPass(
            builder,
            taa,
            taaShader,
            gp::rdg::RDGGroupCount{ getGroupCount(width, 8u), getGroupCount(height, 8u), 1u },
            shadedView != nullptr
        );
    }

    // 7. Wave 6-8: Auto-Exposure Histogram (Async Compute) || Bloom (Graphics Compute)
    static_cast<void>(gp::rdg::addClearUavPass(builder, luminanceHistogram, 0u, RDGPassFlags::AsyncCompute));
    // No view: the edges stay declared and the empty dispatches record nothing.
    const bool hasView = shadedView != nullptr;
    {
        HistogramParams histogram{};
        histogram.globals.params[0] = static_cast<gp::Float32>(width);
        histogram.globals.params[1] = static_cast<gp::Float32>(height);
        histogram.globals.params[2] = kHistogramMinLog2Lum;
        histogram.globals.params[3] = 1.0f / kHistogramLog2LumRange;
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
        exposure.globals.params1[0] = settings.autoExposureMinLuminance;
        exposure.globals.params1[1] = settings.autoExposureMaxLuminance;
        exposure.globals.params1[2] = 0.18f;
        exposure.globals.params1[3] = 0.0f;
        exposure.gHistogram = builder.createSRV(
            luminanceHistogram,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        exposure.gPrevExposure = builder.createSRV(
            exposureHistoryPrev, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
        );
        exposure.gExposureOut = builder.createUAV(
            exposureBuffer, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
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
    }
    {
        BloomParams downsample{};
        downsample.globals.params[0] = static_cast<gp::Float32>(bloomQuarterW);
        downsample.globals.params[1] = static_cast<gp::Float32>(bloomQuarterH);
        downsample.globals.params[2] = settings.bloomThreshold;
        downsample.globals.params[3] = 0.5f;
        downsample.gSource = sceneColorTAA;
        downsample.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        downsample.gOutput = builder.createUAV(bloomQuarter, makeTexture2DUAVDesc());
        const gp::rdg::RDGComputeShader downsampleShader{ passResources.shaders,
                                                          passResources.pipelines,
                                                          settings.shaders.bloomDownsampleCS,
                                                          renderer.m_bloomDownsamplePipeline };
        const gp::rdg::RDGGroupCount downsampleGroups{ hasView ? getGroupCount(bloomQuarterW, 8u) : 0u,
                                                       getGroupCount(bloomQuarterH, 8u),
                                                       1u };
        static_cast<void>(
            gp::rdg::addComputePass(builder, "BloomDownsample", downsample, downsampleShader, downsampleGroups)
        );

        BloomParams upsample{};
        upsample.globals.params[0] = static_cast<gp::Float32>(bloomHalfW);
        upsample.globals.params[1] = static_cast<gp::Float32>(bloomHalfH);
        upsample.globals.params[2] = 1.5f;
        upsample.globals.params[3] = 0.0f;
        upsample.gSource = bloomQuarter;
        upsample.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        upsample.gOutput = builder.createUAV(bloomHalf, makeTexture2DUAVDesc());
        const gp::rdg::RDGComputeShader upsampleShader{ passResources.shaders,
                                                        passResources.pipelines,
                                                        settings.shaders.bloomUpsampleCS,
                                                        renderer.m_bloomUpsamplePipeline };
        const gp::rdg::RDGGroupCount upsampleGroups{ hasView ? getGroupCount(bloomHalfW, 8u) : 0u,
                                                     getGroupCount(bloomHalfH, 8u),
                                                     1u };
        static_cast<void>(gp::rdg::addComputePass(builder, "BloomUpsample", upsample, upsampleShader, upsampleGroups));
    }

    PostProcessData& post = builder.getBlackboard().create<PostProcessData>();
    post.sceneColorTAA = sceneColorTAA;
    post.bloomHalf = bloomHalf;
    post.exposureBuffer = exposureBuffer;
}

}   // namespace gp::renderer
