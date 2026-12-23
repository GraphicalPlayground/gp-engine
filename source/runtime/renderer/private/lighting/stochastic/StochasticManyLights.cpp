// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/stochastic/StochasticManyLights.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/RDGEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

constexpr rhi::resource::TextureCreateFlags kLightTexFlags =
    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

constexpr rhi::resource::BufferUsageFlags kSampleBufFlags = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                            rhi::resource::BufferUsageFlags::ShaderResource |
                                                            rhi::resource::BufferUsageFlags::UnorderedAccess;

[[nodiscard]] constexpr UInt32 divideRoundUp(const UInt32 n, const UInt32 d) noexcept
{
    return (n + d - 1u) / d;
}

[[nodiscard]] rhi::resource::TextureCreateDesc
    makeDirect2DDesc(const char* const name, const UInt32 width, const UInt32 height) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(
               name, static_cast<Int32>(width), static_cast<Int32>(height), rhi::PixelFormat::R16G16B16A16_Float
    )
        .setFlags(kLightTexFlags)
        .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
}

GP_BEGIN_SHADER_PARAMS(StochasticLightsSampleParams)
GP_CONSTANTS(StochasticManyLightsParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gGBufferA)
GP_TEXTURE(gGBufferB)
GP_TEXTURE(gGBufferC)
GP_SRV_BUFFER(gLights)
GP_UAV_BUFFER(gLightSamples)
GP_SRV_BUFFER(gStochasticTileBitmask)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(StochasticLightsTraceParams)
GP_CONSTANTS(StochasticManyLightsParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gGBufferB)
GP_SRV_BUFFER(gLights)
GP_UAV_BUFFER(gLightSamples)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(StochasticLightsDenoiseParams)
GP_CONSTANTS(StochasticManyLightsDenoiseParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gGBufferA)
GP_TEXTURE(gGBufferB)
GP_TEXTURE(gGBufferC)
GP_TEXTURE(gVelocity)
GP_SRV_BUFFER(gLights)
GP_SRV_BUFFER(gLightSamples)
GP_TEXTURE(gPrevDirectLighting)
GP_UAV_TEXTURE(gOutDirectLighting)
GP_TEXTURE(gEnergyLut)
GP_SAMPLER(gLinearClampSampler)
GP_SRV_BUFFER(gMaterialTable)
GP_TEXTURE(gAovMaterial)
GP_TEXTURE(gPrevSceneDepth)
GP_END_SHADER_PARAMS()

}   // namespace

StochasticManyLightsHistory::~StochasticManyLightsHistory() noexcept
{
    release();
}

bool StochasticManyLightsHistory::ensureAllocated(const UInt32 width, const UInt32 height) noexcept
{
    if (width == 0u || height == 0u)
    {
        return false;
    }
    if (m_width == width && m_height == height && m_history[0].isValid() && m_history[1].isValid())
    {
        return true;
    }

    release();
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    m_history[0] = cmdList.createTexture(makeDirect2DDesc("StochasticManyLightsHistory0", width, height));
    m_history[1] = cmdList.createTexture(makeDirect2DDesc("StochasticManyLightsHistory1", width, height));
    if (!m_history[0].isValid() || !m_history[1].isValid())
    {
        release();
        return false;
    }

    m_width = width;
    m_height = height;
    m_writeSlot = 0u;
    m_hasValidHistory = false;
    return true;
}

void StochasticManyLightsHistory::advanceFrame() noexcept
{
    if (m_history[0].isValid() && m_history[1].isValid())
    {
        m_writeSlot ^= 1u;
        m_hasValidHistory = true;
    }
}

void StochasticManyLightsHistory::release() noexcept
{
    m_history[0].reset();
    m_history[1].reset();
    m_width = 0u;
    m_height = 0u;
    m_writeSlot = 0u;
    m_hasValidHistory = false;
}

rhi::resource::Texture* StochasticManyLightsHistory::getCurrentTexture() const noexcept
{
    return m_history[m_writeSlot].get();
}

rhi::resource::Texture* StochasticManyLightsHistory::getPreviousTexture() const noexcept
{
    return m_history[1u - m_writeSlot].get();
}

bool StochasticManyLightsHistory::hasValidHistory() const noexcept
{
    return m_hasValidHistory;
}

StochasticManyLightsFrameData addStochasticManyLightsPasses(
    rdg::RDGBuilder& builder, StochasticManyLightsHistory& history, const StochasticManyLightsInputs& inputs
) noexcept
{
    StochasticManyLightsFrameData frameData{};
    if (!inputs.sceneDepth.isValid() || !inputs.gbufferAlbedo.isValid() || !inputs.gbufferNormal.isValid() ||
        !inputs.gbufferMatParams.isValid() || !inputs.lightsBuffer.isValid() || !inputs.materialAov.isValid() ||
        !inputs.materialTable.isValid() || inputs.materialCapacity == 0u || !inputs.energyLut.isValid() ||
        inputs.linearClampSampler == nullptr || inputs.width == 0u || inputs.height == 0u)
    {
        return frameData;
    }

    const UInt32 sampleCapacity = math::max(computeStochasticLightSampleCapacity(inputs.width, inputs.height), 1u);
    const UInt32 safeLightCount = math::max(inputs.lightCount, 1u);
    const bool hasPersistent = history.ensureAllocated(inputs.width, inputs.height);

    rhi::resource::BufferDesc sampleBufDesc{};
    sampleBufDesc.size = sampleCapacity * static_cast<UInt32>(sizeof(StochasticLightSampleGpu));
    sampleBufDesc.stride = static_cast<UInt32>(sizeof(StochasticLightSampleGpu));
    sampleBufDesc.usage = kSampleBufFlags;
    const rdg::RDGBufferHandle sampleBuffer = builder.createBuffer("StochasticLightSamples", sampleBufDesc);

    rdg::RDGTextureHandle outDirect{};
    rdg::RDGTextureHandle prevDirect{};
    if (hasPersistent)
    {
        outDirect = builder.importExternalTexture(
            "StochasticDirectLighting",
            history.getCurrentTexture(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        prevDirect = builder.importExternalTexture(
            "PrevStochasticDirectLighting",
            history.getPreviousTexture(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
    }
    else
    {
        outDirect = builder.createTexture(
            "StochasticDirectLighting", makeDirect2DDesc("StochasticDirectLighting", inputs.width, inputs.height)
        );
        prevDirect = builder.createTexture(
            "PrevStochasticDirectLighting",
            makeDirect2DDesc("PrevStochasticDirectLighting", inputs.width, inputs.height)
        );
    }

    const rhi::view::ViewDesc lightsSrvDesc = rhi::view::ViewDesc::createBufferSRV()
                                                  .setType(rhi::view::BufferViewType::Structured)
                                                  .setStride(static_cast<UInt32>(sizeof(GpuLight)))
                                                  .setNumElements(safeLightCount)
                                                  .asViewDesc();
    const rhi::view::ViewDesc samplesUavDesc = rhi::view::ViewDesc::createBufferUAV()
                                                   .setType(rhi::view::BufferViewType::Structured)
                                                   .setStride(static_cast<UInt32>(sizeof(StochasticLightSampleGpu)))
                                                   .setNumElements(sampleCapacity)
                                                   .asViewDesc();
    const rhi::view::ViewDesc samplesSrvDesc = rhi::view::ViewDesc::createBufferSRV()
                                                   .setType(rhi::view::BufferViewType::Structured)
                                                   .setStride(static_cast<UInt32>(sizeof(StochasticLightSampleGpu)))
                                                   .setNumElements(sampleCapacity)
                                                   .asViewDesc();
    const rdg::RDGGroupCount screenGroups{ divideRoundUp(inputs.width, 8u), divideRoundUp(inputs.height, 8u), 1u };

    const bool useTileBitmask =
        inputs.stochasticTileBitmask.isValid() && inputs.stochasticTileCountX > 0u && inputs.stochasticTileCountY > 0u;
    rdg::RDGBufferHandle tileBitmaskBuf = inputs.stochasticTileBitmask;
    UInt32 tileBitmaskCount = inputs.stochasticTileCountX * inputs.stochasticTileCountY;
    if (!useTileBitmask)
    {
        rhi::resource::BufferDesc dummyDesc{};
        dummyDesc.size = static_cast<UInt32>(sizeof(UInt32));
        dummyDesc.stride = static_cast<UInt32>(sizeof(UInt32));
        dummyDesc.usage = kSampleBufFlags;
        tileBitmaskBuf = builder.createBuffer("StochasticLightsDummyTileMask", dummyDesc);
        tileBitmaskCount = 1u;
    }

    // Pass 1: Fixed-budget RIS light sampling (O(candidates) per pixel regardless of total scene light count).
    StochasticLightsSampleParams sampleParams{};
    rendercore::toGpuColumnMajor(inputs.viewProj, sampleParams.globals.viewProj);
    rendercore::toGpuColumnMajor(inputs.invViewProj, sampleParams.globals.invViewProj);
    sampleParams.globals.cameraPosAndPad[0] = inputs.cameraPosition.x;
    sampleParams.globals.cameraPosAndPad[1] = inputs.cameraPosition.y;
    sampleParams.globals.cameraPosAndPad[2] = inputs.cameraPosition.z;
    sampleParams.globals.cameraPosAndPad[3] = 4.0f;
    sampleParams.globals.dimsAndLights[0] = inputs.width;
    sampleParams.globals.dimsAndLights[1] = inputs.height;
    sampleParams.globals.dimsAndLights[2] = inputs.lightCount;
    sampleParams.globals.dimsAndLights[3] = inputs.frameIndex;
    sampleParams.globals.risParams[0] = math::clamp(inputs.candidateCount, 4u, 32u);
    sampleParams.globals.risParams[1] = kStochasticLightsSamplesPerPixel;
    sampleParams.globals.risParams[2] = 16u;
    sampleParams.globals.risParams[3] = inputs.tlasIndex;
    sampleParams.globals.tileParams[0] = useTileBitmask ? inputs.stochasticTileCountX : 0u;
    sampleParams.globals.tileParams[1] = useTileBitmask ? inputs.stochasticTileCountY : 0u;
    sampleParams.gSceneDepth = inputs.sceneDepth;
    sampleParams.gGBufferA = inputs.gbufferAlbedo;
    sampleParams.gGBufferB = inputs.gbufferNormal;
    sampleParams.gGBufferC = inputs.gbufferMatParams;
    sampleParams.gLights = builder.createSRV(inputs.lightsBuffer, lightsSrvDesc);
    sampleParams.gLightSamples = builder.createUAV(sampleBuffer, samplesUavDesc);
    sampleParams.gStochasticTileBitmask = builder.createSRV(
        tileBitmaskBuf,
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<UInt32>(sizeof(UInt32)))
            .setNumElements(tileBitmaskCount)
            .asViewDesc()
    );

    static_cast<void>(rdg::addComputePass(
        builder,
        "StochasticManyLightsSample",
        sampleParams,
        inputs.sampleShader,
        screenGroups,
        rdg::RDGPassFlags::AsyncCompute
    ));

    // Pass 2: Tiered visibility tracing (screen-space contact trace -> VSM/ray-query fallback) on fixed samples.
    StochasticLightsTraceParams traceParams{};
    traceParams.globals = sampleParams.globals;
    traceParams.gSceneDepth = inputs.sceneDepth;
    traceParams.gGBufferB = inputs.gbufferNormal;
    traceParams.gLights = builder.createSRV(inputs.lightsBuffer, lightsSrvDesc);
    traceParams.gLightSamples = builder.createUAV(sampleBuffer, samplesUavDesc);

    static_cast<void>(rdg::addComputePass(
        builder,
        "StochasticManyLightsTrace",
        traceParams,
        inputs.traceShader,
        screenGroups,
        rdg::RDGPassFlags::AsyncCompute
    ));

    // Pass 3: Shade visible stochastic samples + spatiotemporal bilateral denoiser.
    StochasticLightsDenoiseParams denoiseParams{};
    rendercore::toGpuColumnMajor(inputs.invViewProj, denoiseParams.globals.invViewProj);
    denoiseParams.globals.cameraPosAndAlpha[0] = inputs.cameraPosition.x;
    denoiseParams.globals.cameraPosAndAlpha[1] = inputs.cameraPosition.y;
    denoiseParams.globals.cameraPosAndAlpha[2] = inputs.cameraPosition.z;
    denoiseParams.globals.cameraPosAndAlpha[3] = 0.15f;
    denoiseParams.globals.dimsAndHistory[0] = inputs.width;
    denoiseParams.globals.dimsAndHistory[1] = inputs.height;
    // A camera cut or a missing depth leaves nothing to check the history against, so it is not used.
    denoiseParams.globals.dimsAndHistory[2] =
        (history.hasValidHistory() && inputs.hasPrevViewProj && inputs.prevSceneDepth.isValid()) ? 1u : 0u;
    rendercore::toGpuColumnMajor(
        inputs.hasPrevViewProj ? inputs.prevViewProj.inversed() : inputs.invViewProj,
        denoiseParams.globals.invPrevViewProj
    );
    denoiseParams.globals.dimsAndHistory[3] = inputs.lightCount;
    denoiseParams.gSceneDepth = inputs.sceneDepth;
    denoiseParams.gGBufferA = inputs.gbufferAlbedo;
    denoiseParams.gGBufferB = inputs.gbufferNormal;
    denoiseParams.gGBufferC = inputs.gbufferMatParams;
    denoiseParams.gVelocity = inputs.velocity.isValid() ? inputs.velocity : inputs.gbufferNormal;
    denoiseParams.gLights = builder.createSRV(inputs.lightsBuffer, lightsSrvDesc);
    denoiseParams.gLightSamples = builder.createSRV(sampleBuffer, samplesSrvDesc);
    denoiseParams.gPrevDirectLighting = prevDirect;
    denoiseParams.gPrevSceneDepth = inputs.prevSceneDepth.isValid() ? inputs.prevSceneDepth : inputs.sceneDepth;
    denoiseParams.gEnergyLut = inputs.energyLut;
    denoiseParams.gLinearClampSampler = inputs.linearClampSampler;
    denoiseParams.gMaterialTable = builder.createSRV(
        inputs.materialTable,
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<UInt32>(sizeof(GpuMaterial)))
            .setNumElements(inputs.materialCapacity)
            .asViewDesc()
    );
    denoiseParams.gAovMaterial = inputs.materialAov;
    denoiseParams.gOutDirectLighting = builder.createUAV(
        outDirect,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    static_cast<void>(rdg::addComputePass(
        builder,
        "StochasticManyLightsDenoise",
        denoiseParams,
        inputs.denoiseShader,
        screenGroups,
        rdg::RDGPassFlags::AsyncCompute
    ));

    frameData.lightSamples = sampleBuffer;
    frameData.directLighting = outDirect;
    frameData.lightCount = inputs.lightCount;
    frameData.fixedSampleCapacity = sampleCapacity;
    frameData.hasValidHistory = history.hasValidHistory();
    static_cast<void>(builder.getBlackboard().create<StochasticManyLightsFrameData>(frameData));
    return frameData;
}

}   // namespace gp::renderer
