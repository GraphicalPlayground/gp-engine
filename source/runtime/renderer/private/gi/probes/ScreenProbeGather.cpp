// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/probes/ScreenProbeGather.hpp"
#include "atmosphere/AtmospherePasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/RDGEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

constexpr rhi::resource::TextureCreateFlags kStorageTexFlags =
    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

constexpr rhi::resource::BufferUsageFlags kStructuredRwFlags = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                               rhi::resource::BufferUsageFlags::ShaderResource |
                                                               rhi::resource::BufferUsageFlags::UnorderedAccess;

[[nodiscard]] constexpr UInt32 divideRoundUp(const UInt32 n, const UInt32 d) noexcept
{
    return (n + d - 1u) / d;
}

[[nodiscard]] rhi::resource::TextureCreateDesc
    makeStorage2DDesc(const char* const name, const UInt32 width, const UInt32 height) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(
               name, static_cast<Int32>(width), static_cast<Int32>(height), rhi::PixelFormat::R16G16B16A16_Float
    )
        .setFlags(kStorageTexFlags)
        .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
}

[[nodiscard]] rhi::resource::BufferDesc makeStructuredRwBufferDesc(const UInt32 count, const UInt32 stride) noexcept
{
    rhi::resource::BufferDesc desc{};
    desc.size = count * stride;
    desc.stride = stride;
    desc.usage = kStructuredRwFlags;
    return desc;
}

[[nodiscard]] rhi::view::ViewDesc makeTexture2DUavDesc() noexcept
{
    return rhi::view::ViewDesc::createTextureUAV()
        .setDimension(rhi::resource::TextureDimension::Texture2D)
        .setMipLevel(0u)
        .asViewDesc();
}

[[nodiscard]] rhi::view::ViewDesc makeStructuredUavDesc(const UInt32 stride, const UInt32 count) noexcept
{
    return rhi::view::ViewDesc::createBufferUAV()
        .setType(rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

[[nodiscard]] rhi::view::ViewDesc makeStructuredSrvDesc(const UInt32 stride, const UInt32 count) noexcept
{
    return rhi::view::ViewDesc::createBufferSRV()
        .setType(rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

GP_BEGIN_SHADER_PARAMS(ScreenProbePlaceParams)
GP_CONSTANTS(ScreenProbePlaceParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gWorldNormal)
GP_UAV_BUFFER(gUniformProbes)
GP_UAV_BUFFER(gAdaptiveProbes)
GP_UAV_BUFFER(gAdaptiveCount)
GP_SRV_BUFFER(gStochasticTileBitmask)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(ScreenProbeTraceParams)
GP_CONSTANTS(ScreenProbeTraceParamsGpu, globals)
GP_SRV_BUFFER(gUniformProbes)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gSceneColorPrev)
GP_TEXTURE(gPrevProbeAtlas)
GP_TEXTURE(gRadianceCacheAtlas)
GP_UAV_TEXTURE(gProbeRadianceAtlas)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gMaterialTable)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gGlobalSdfVolume)
GP_SRV_BUFFER(gSurfaceCacheCards)
GP_TEXTURE(gSurfaceCacheLighting)
GP_SAMPLER(gLinearWrapSampler)
GP_TEXTURE(gPrevSceneDepth)
GP_SRV_BUFFER(gLights)
GP_SRV_BUFFER(gEmissiveDraws)
GP_TEXTURE(gSkyIBL)
GP_TEXTURE(gEnergyLut)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(ScreenProbeSpatialFilterParams)
GP_CONSTANTS(ScreenProbeFilterParamsGpu, globals)
GP_SRV_BUFFER(gUniformProbes)
GP_TEXTURE(gProbeRadianceAtlas)
GP_UAV_TEXTURE(gFilteredProbeAtlas)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(ScreenProbeInterpolateParams)
GP_CONSTANTS(ScreenProbeFilterParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gWorldNormal)
GP_TEXTURE(gVelocity)
GP_SRV_BUFFER(gUniformProbes)
GP_TEXTURE(gFilteredProbeAtlas)
GP_TEXTURE(gPrevDiffuseGi)
GP_UAV_TEXTURE(gOutDiffuseGi)
GP_TEXTURE(gPrevSceneDepth)
GP_TEXTURE(gMetallicRoughness)
GP_TEXTURE(gPrevRoughSpecular)
GP_UAV_TEXTURE(gOutRoughSpecular)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(BentNormalAoParams)
GP_CONSTANTS(BentNormalAoParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_UAV_TEXTURE(gBentNormalAoOut)
GP_END_SHADER_PARAMS()

}   // namespace

ScreenProbeHistory::~ScreenProbeHistory() noexcept
{
    release();
}

bool ScreenProbeHistory::ensureAllocated(const UInt32 width, const UInt32 height) noexcept
{
    if (width == 0u || height == 0u)
    {
        return false;
    }

    if (m_width == width && m_height == height && m_probeAtlas[0].isValid() && m_probeAtlas[1].isValid() &&
        m_diffuseGi[0].isValid() && m_diffuseGi[1].isValid() && m_roughSpecular[0].isValid() &&
        m_roughSpecular[1].isValid())
    {
        return true;
    }

    release();
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }

    UInt32 probesX = 1u;
    UInt32 probesY = 1u;
    computeScreenProbeGridSize(width, height, probesX, probesY);
    UInt32 atlasW = kScreenProbeOctRes;
    UInt32 atlasH = kScreenProbeOctRes;
    computeScreenProbeAtlasSize(probesX, probesY, atlasW, atlasH);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    m_probeAtlas[0] = cmdList.createTexture(makeStorage2DDesc("ScreenProbeAtlas0", atlasW, atlasH));
    m_probeAtlas[1] = cmdList.createTexture(makeStorage2DDesc("ScreenProbeAtlas1", atlasW, atlasH));
    m_diffuseGi[0] = cmdList.createTexture(makeStorage2DDesc("ScreenProbeDiffuseGi0", width, height));
    m_diffuseGi[1] = cmdList.createTexture(makeStorage2DDesc("ScreenProbeDiffuseGi1", width, height));
    m_roughSpecular[0] = cmdList.createTexture(makeStorage2DDesc("ScreenProbeRoughSpecular0", width, height));
    m_roughSpecular[1] = cmdList.createTexture(makeStorage2DDesc("ScreenProbeRoughSpecular1", width, height));
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi != nullptr)
    {
        m_fallbackClampSampler = rhi->createSamplerState(
            rhi::pipeline::SamplerStateDesc(
                rhi::pipeline::SamplerFilter::Bilinear,
                rhi::pipeline::SamplerAddressMode::Clamp,
                rhi::pipeline::SamplerAddressMode::Clamp,
                rhi::pipeline::SamplerAddressMode::Clamp
            )
        );
        m_fallbackWrapSampler = rhi->createSamplerState(
            rhi::pipeline::SamplerStateDesc(
                rhi::pipeline::SamplerFilter::Bilinear,
                rhi::pipeline::SamplerAddressMode::Wrap,
                rhi::pipeline::SamplerAddressMode::Wrap,
                rhi::pipeline::SamplerAddressMode::Wrap
            )
        );
    }

    if (!m_probeAtlas[0].isValid() || !m_probeAtlas[1].isValid() || !m_diffuseGi[0].isValid() ||
        !m_diffuseGi[1].isValid() || !m_roughSpecular[0].isValid() || !m_roughSpecular[1].isValid())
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

void ScreenProbeHistory::advanceFrame() noexcept
{
    if (m_probeAtlas[0].isValid() && m_probeAtlas[1].isValid())
    {
        m_writeSlot ^= 1u;
        m_hasValidHistory = true;
    }
}

void ScreenProbeHistory::release() noexcept
{
    m_probeAtlas[0].reset();
    m_probeAtlas[1].reset();
    m_diffuseGi[0].reset();
    m_diffuseGi[1].reset();
    m_roughSpecular[0].reset();
    m_roughSpecular[1].reset();
    m_fallbackClampSampler.reset();
    m_fallbackWrapSampler.reset();
    m_width = 0u;
    m_height = 0u;
    m_writeSlot = 0u;
    m_hasValidHistory = false;
}

rhi::resource::Texture* ScreenProbeHistory::getCurrentProbeAtlas() const noexcept
{
    return m_probeAtlas[m_writeSlot].get();
}

rhi::resource::Texture* ScreenProbeHistory::getPreviousProbeAtlas() const noexcept
{
    return m_probeAtlas[1u - m_writeSlot].get();
}

rhi::resource::Texture* ScreenProbeHistory::getCurrentDiffuseGi() const noexcept
{
    return m_diffuseGi[m_writeSlot].get();
}

rhi::resource::Texture* ScreenProbeHistory::getPreviousDiffuseGi() const noexcept
{
    return m_diffuseGi[1u - m_writeSlot].get();
}

rhi::resource::Texture* ScreenProbeHistory::getCurrentRoughSpecular() const noexcept
{
    return m_roughSpecular[m_writeSlot].get();
}

rhi::resource::Texture* ScreenProbeHistory::getPreviousRoughSpecular() const noexcept
{
    return m_roughSpecular[1u - m_writeSlot].get();
}

bool ScreenProbeHistory::hasValidHistory() const noexcept
{
    return m_hasValidHistory;
}

rhi::pipeline::SamplerState* ScreenProbeHistory::getFallbackClampSampler() const noexcept
{
    return m_fallbackClampSampler.get();
}

rhi::pipeline::SamplerState* ScreenProbeHistory::getFallbackWrapSampler() const noexcept
{
    return m_fallbackWrapSampler.get();
}

ScreenProbeFrameData addScreenProbeGatherPasses(
    rdg::RDGBuilder& builder, ScreenProbeHistory& history, const ScreenProbeGatherInputs& inputs
) noexcept
{
    ScreenProbeFrameData frameData{};
    if (!inputs.sceneDepth.isValid() || !inputs.worldNormal.isValid() || !inputs.metallicRoughness.isValid() ||
        inputs.width == 0u || inputs.height == 0u)
    {
        return frameData;
    }

    UInt32 probesX = 1u;
    UInt32 probesY = 1u;
    computeScreenProbeGridSize(inputs.width, inputs.height, probesX, probesY);
    UInt32 atlasW = kScreenProbeOctRes;
    UInt32 atlasH = kScreenProbeOctRes;
    computeScreenProbeAtlasSize(probesX, probesY, atlasW, atlasH);

    const UInt32 uniformProbeCount = probesX * probesY;
    const bool hasPersistent = history.ensureAllocated(inputs.width, inputs.height);

    const rdg::RDGBufferHandle uniformProbes = builder.createBuffer(
        "ScreenProbesUniform",
        makeStructuredRwBufferDesc(uniformProbeCount, static_cast<UInt32>(sizeof(ScreenProbeHeaderGpu)))
    );
    const rdg::RDGBufferHandle adaptiveProbes = builder.createBuffer(
        "ScreenProbesAdaptive",
        makeStructuredRwBufferDesc(kScreenProbeMaxAdaptiveCount, static_cast<UInt32>(sizeof(ScreenProbeHeaderGpu)))
    );
    const rdg::RDGBufferHandle adaptiveCount = builder.createBuffer(
        "ScreenProbesAdaptiveCount", makeStructuredRwBufferDesc(1u, static_cast<UInt32>(sizeof(UInt32)))
    );
    static_cast<void>(rdg::addClearUavPass(builder, adaptiveCount, 0u, rdg::RDGPassFlags::AsyncCompute));

    rdg::RDGTextureHandle probeAtlas{};
    rdg::RDGTextureHandle prevProbeAtlas{};
    rdg::RDGTextureHandle diffuseGi{};
    rdg::RDGTextureHandle prevDiffuseGi{};
    rdg::RDGTextureHandle roughSpecular{};
    rdg::RDGTextureHandle prevRoughSpecular{};

    if (hasPersistent)
    {
        probeAtlas = builder.importExternalTexture(
            "ScreenProbeAtlas",
            history.getCurrentProbeAtlas(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        prevProbeAtlas = builder.importExternalTexture(
            "PrevScreenProbeAtlas",
            history.getPreviousProbeAtlas(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        diffuseGi = builder.importExternalTexture(
            "ScreenProbeDiffuseGI",
            history.getCurrentDiffuseGi(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        prevDiffuseGi = builder.importExternalTexture(
            "PrevScreenProbeDiffuseGI",
            history.getPreviousDiffuseGi(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        roughSpecular = builder.importExternalTexture(
            "ScreenProbeRoughSpecular",
            history.getCurrentRoughSpecular(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        prevRoughSpecular = builder.importExternalTexture(
            "PrevScreenProbeRoughSpecular",
            history.getPreviousRoughSpecular(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
    }
    else
    {
        probeAtlas = builder.createTexture("ScreenProbeAtlas", makeStorage2DDesc("ScreenProbeAtlas", atlasW, atlasH));
        prevProbeAtlas =
            builder.createTexture("PrevScreenProbeAtlas", makeStorage2DDesc("PrevScreenProbeAtlas", atlasW, atlasH));
        diffuseGi = builder.createTexture(
            "ScreenProbeDiffuseGI", makeStorage2DDesc("ScreenProbeDiffuseGI", inputs.width, inputs.height)
        );
        prevDiffuseGi = builder.createTexture(
            "PrevScreenProbeDiffuseGI", makeStorage2DDesc("PrevScreenProbeDiffuseGI", inputs.width, inputs.height)
        );
        roughSpecular = builder.createTexture(
            "ScreenProbeRoughSpecular", makeStorage2DDesc("ScreenProbeRoughSpecular", inputs.width, inputs.height)
        );
        prevRoughSpecular = builder.createTexture(
            "PrevScreenProbeRoughSpecular",
            makeStorage2DDesc("PrevScreenProbeRoughSpecular", inputs.width, inputs.height)
        );
    }

    const rhi::view::ViewDesc uniformUavDesc =
        makeStructuredUavDesc(static_cast<UInt32>(sizeof(ScreenProbeHeaderGpu)), uniformProbeCount);
    const rhi::view::ViewDesc adaptiveUavDesc =
        makeStructuredUavDesc(static_cast<UInt32>(sizeof(ScreenProbeHeaderGpu)), kScreenProbeMaxAdaptiveCount);
    const rhi::view::ViewDesc countUavDesc = makeStructuredUavDesc(static_cast<UInt32>(sizeof(UInt32)), 1u);
    const rhi::view::ViewDesc uniformSrvDesc =
        makeStructuredSrvDesc(static_cast<UInt32>(sizeof(ScreenProbeHeaderGpu)), uniformProbeCount);
    const rhi::view::ViewDesc tex2dUavDesc = makeTexture2DUavDesc();

    // Pass 1: Adaptive screen-probe placement (16px uniform grid + discontinuity refinement).
    const bool useTileBitmask =
        inputs.stochasticTileBitmask.isValid() && inputs.stochasticTileCountX > 0u && inputs.stochasticTileCountY > 0u;
    rdg::RDGBufferHandle tileBitmaskBuf = inputs.stochasticTileBitmask;
    UInt32 tileBitmaskCount = inputs.stochasticTileCountX * inputs.stochasticTileCountY;
    if (!useTileBitmask)
    {
        tileBitmaskBuf = builder.createBuffer(
            "ScreenProbeDummyTileMask", makeStructuredRwBufferDesc(1u, static_cast<UInt32>(sizeof(UInt32)))
        );
        tileBitmaskCount = 1u;
    }

    ScreenProbePlaceParams placeParams{};
    rendercore::toGpuColumnMajor(inputs.invViewProj, placeParams.globals.invViewProj);
    placeParams.globals.screenAndGridDims[0] = inputs.width;
    placeParams.globals.screenAndGridDims[1] = inputs.height;
    placeParams.globals.screenAndGridDims[2] = probesX;
    placeParams.globals.screenAndGridDims[3] = probesY;
    placeParams.globals.adaptiveAndFrame[0] = kScreenProbeMaxAdaptiveCount;
    placeParams.globals.adaptiveAndFrame[1] = inputs.frameIndex;
    placeParams.globals.adaptiveAndFrame[2] = useTileBitmask ? inputs.stochasticTileCountX : 0u;
    placeParams.globals.adaptiveAndFrame[3] = useTileBitmask ? inputs.stochasticTileCountY : 0u;
    placeParams.gSceneDepth = inputs.sceneDepth;
    placeParams.gWorldNormal = inputs.worldNormal;
    placeParams.gUniformProbes = builder.createUAV(uniformProbes, uniformUavDesc);
    placeParams.gAdaptiveProbes = builder.createUAV(adaptiveProbes, adaptiveUavDesc);
    placeParams.gAdaptiveCount = builder.createUAV(adaptiveCount, countUavDesc);
    placeParams.gStochasticTileBitmask =
        builder.createSRV(tileBitmaskBuf, makeStructuredSrvDesc(static_cast<UInt32>(sizeof(UInt32)), tileBitmaskCount));

    static_cast<void>(rdg::addComputePass(
        builder,
        "ScreenProbePlace",
        placeParams,
        inputs.placeShader,
        rdg::RDGGroupCount{ divideRoundUp(probesX, 8u), divideRoundUp(probesY, 8u), 1u },
        rdg::RDGPassFlags::AsyncCompute
    ));

    // A camera cut or a missing depth leaves nothing to check the history against, so it is not used.
    const bool canReuseHistory = history.hasValidHistory() && inputs.hasPrevViewProj && inputs.prevSceneDepth.isValid();
    const rdg::RDGTextureHandle prevSceneDepth =
        inputs.prevSceneDepth.isValid() ? inputs.prevSceneDepth : inputs.sceneDepth;
    const math::Matrix4x4F invPrevViewProj =
        inputs.hasPrevViewProj ? inputs.prevViewProj.inversed() : inputs.invViewProj;

    // Pass 2: BRDF x lighting importance-sampled octahedral probe tracing.
    ScreenProbeTraceParams traceParams{};
    rendercore::toGpuColumnMajor(inputs.viewProj, traceParams.globals.viewProj);
    rendercore::toGpuColumnMajor(inputs.invViewProj, traceParams.globals.invViewProj);
    rendercore::toGpuColumnMajor(
        inputs.hasPrevViewProj ? inputs.prevViewProj : inputs.viewProj, traceParams.globals.prevViewProj
    );
    traceParams.globals.screenAndGridDims[0] = inputs.width;
    traceParams.globals.screenAndGridDims[1] = inputs.height;
    traceParams.globals.screenAndGridDims[2] = probesX;
    traceParams.globals.screenAndGridDims[3] = probesY;
    traceParams.globals.traceAndFrame[0] = inputs.frameIndex;
    traceParams.globals.traceAndFrame[1] = 24u;
    traceParams.globals.traceAndFrame[2] = canReuseHistory ? 1u : 0u;
    traceParams.globals.traceAndFrame[3] = inputs.tlasIndex;
    traceParams.globals.skyAndRayParams[0] = inputs.skyRadiance[0];
    traceParams.globals.skyAndRayParams[1] = inputs.skyRadiance[1];
    traceParams.globals.skyAndRayParams[2] = inputs.skyRadiance[2];
    traceParams.globals.skyAndRayParams[3] = inputs.maxTraceDistance;
    traceParams.globals.sunDirection[0] = inputs.sunDirection[0];
    traceParams.globals.sunDirection[1] = inputs.sunDirection[1];
    traceParams.globals.sunDirection[2] = inputs.sunDirection[2];
    traceParams.globals.sunIrradiance[0] = inputs.sunIrradiance[0];
    traceParams.globals.sunIrradiance[1] = inputs.sunIrradiance[1];
    traceParams.globals.sunIrradiance[2] = inputs.sunIrradiance[2];
    traceParams.globals.sunDirection[3] = inputs.prevInvPreExposure;
    traceParams.globals.sunIrradiance[3] = inputs.maxRayRadiance;
    traceParams.globals.sceneCountsAndRc[0] = inputs.instanceCapacity;
    traceParams.globals.sceneCountsAndRc[1] = inputs.materialCapacity;
    traceParams.globals.sceneCountsAndRc[2] =
        (inputs.hasRadianceCache && inputs.radianceCacheAtlas.isValid()) ? 1u : 0u;
    traceParams.globals.geometryPool = inputs.geometryPool;
    traceParams.globals.radianceCache = inputs.radianceCacheParams;
    const bool hasGlobalSdf = inputs.globalSdfAtlas.isValid() && inputs.sdfLevelCount > 0u;
    const bool hasSurfaceCache =
        inputs.surfaceCacheCards.isValid() && inputs.surfaceCacheAtlas.isValid() && inputs.surfaceCacheCardCount > 0u;
    traceParams.globals.sdfAndScParams[0] = hasGlobalSdf ? math::min(inputs.sdfLevelCount, kClipmap3DMaxLevels) : 0u;
    traceParams.globals.sdfAndScParams[1] = hasSurfaceCache ? inputs.surfaceCacheCardCount : 0u;
    traceParams.globals.sdfAndScParams[2] = 32u;
    for (UInt32 lv = 0u; lv < kClipmap3DMaxLevels; ++lv)
    {
        traceParams.globals.sdfLevels[lv] = inputs.sdfLevels[lv];
    }
    rendercore::toGpuColumnMajor(invPrevViewProj, traceParams.globals.invPrevViewProj);
    traceParams.gPrevSceneDepth = prevSceneDepth;
    traceParams.gUniformProbes = builder.createSRV(uniformProbes, uniformSrvDesc);
    traceParams.gSceneDepth = inputs.sceneDepth;
    traceParams.gSceneColorPrev = inputs.sceneColorPrev.isValid() ? inputs.sceneColorPrev : prevDiffuseGi;
    traceParams.gPrevProbeAtlas = prevProbeAtlas;
    traceParams.gRadianceCacheAtlas =
        (inputs.hasRadianceCache && inputs.radianceCacheAtlas.isValid()) ? inputs.radianceCacheAtlas : prevProbeAtlas;
    traceParams.gProbeRadianceAtlas = builder.createUAV(probeAtlas, tex2dUavDesc);
    if (inputs.instanceData.isValid() && inputs.worldFromLocal.isValid() && inputs.materialTable.isValid())
    {
        traceParams.gInstanceData = builder.createSRV(
            inputs.instanceData,
            makeStructuredSrvDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), inputs.instanceCapacity)
        );
        traceParams.gWorldFromLocal = builder.createSRV(
            inputs.worldFromLocal,
            makeStructuredSrvDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), inputs.instanceCapacity)
        );
        traceParams.gMaterialTable = builder.createSRV(
            inputs.materialTable,
            makeStructuredSrvDesc(static_cast<UInt32>(sizeof(GpuMaterial)), inputs.materialCapacity)
        );
    }
    traceParams.globals.rayLightParams[0] = inputs.rayLights.firstLocalLight;
    traceParams.globals.rayLightParams[1] = inputs.rayLights.localLightCount;
    traceParams.globals.rayLightParams[2] = inputs.rayLights.emissiveDrawCount;
    traceParams.globals.rayLightParams[3] = inputs.rayLights.sky.isValid() ? kSkyCaptureQuadrantSize : 0u;
    traceParams.gSkyIBL = inputs.rayLights.sky.isValid() ? inputs.rayLights.sky : inputs.sceneDepth;
    traceParams.gEnergyLut = inputs.rayLights.energyLut;
    if (inputs.rayLights.isValid())
    {
        traceParams.gLights = builder.createSRV(
            inputs.rayLights.lights,
            makeStructuredSrvDesc(
                static_cast<UInt32>(sizeof(GpuLight)),
                math::max(inputs.rayLights.firstLocalLight + inputs.rayLights.localLightCount, 1u)
            )
        );
        traceParams.gEmissiveDraws = builder.createSRV(
            inputs.rayLights.emissiveDraws,
            makeStructuredSrvDesc(
                static_cast<UInt32>(sizeof(GiEmissiveDraw)), math::max(inputs.rayLights.emissiveDrawCount, 1u)
            )
        );
    }
    traceParams.gLinearClampSampler =
        (inputs.linearClampSampler != nullptr) ? inputs.linearClampSampler : history.getFallbackClampSampler();
    traceParams.gLinearWrapSampler =
        (inputs.linearWrapSampler != nullptr)
            ? inputs.linearWrapSampler
            : ((history.getFallbackWrapSampler() != nullptr) ? history.getFallbackWrapSampler()
                                                             : traceParams.gLinearClampSampler);
    traceParams.gSurfaceCacheLighting = hasSurfaceCache ? inputs.surfaceCacheAtlas : prevProbeAtlas;
    if (hasSurfaceCache)
    {
        traceParams.gSurfaceCacheCards = builder.createSRV(
            inputs.surfaceCacheCards,
            makeStructuredSrvDesc(static_cast<UInt32>(sizeof(SurfaceCacheCardGpu)), inputs.surfaceCacheCardCount)
        );
    }
    else
    {
        const rdg::RDGBufferHandle dummyCards = builder.createBuffer(
            "ScreenProbeDummyScCards", makeStructuredRwBufferDesc(1u, static_cast<UInt32>(sizeof(SurfaceCacheCardGpu)))
        );
        traceParams.gSurfaceCacheCards =
            builder.createSRV(dummyCards, makeStructuredSrvDesc(static_cast<UInt32>(sizeof(SurfaceCacheCardGpu)), 1u));
    }
    if (hasGlobalSdf)
    {
        traceParams.gGlobalSdfVolume = inputs.globalSdfAtlas;
    }
    else
    {
        traceParams.gGlobalSdfVolume = builder.createTexture(
            "ScreenProbeDummySdf3D",
            rhi::resource::TextureCreateDesc::create3D("ScreenProbeDummySdf3D", 1, 1, 1, rhi::PixelFormat::R16_Float)
                .setFlags(kStorageTexFlags)
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
    }

    static_cast<void>(rdg::addComputePass(
        builder,
        "ScreenProbeTrace",
        traceParams,
        inputs.traceShader,
        rdg::RDGGroupCount{ probesX, probesY, 1u },
        rdg::RDGPassFlags::AsyncCompute
    ));

    // Pass 3: Spatial probe-to-probe filtering: 3x3 probes per pass, twice as far apart in each.
    ScreenProbeSpatialFilterParams spatialParams{};
    rendercore::toGpuColumnMajor(inputs.invViewProj, spatialParams.globals.invViewProj);
    spatialParams.globals.screenAndGridDims[0] = inputs.width;
    spatialParams.globals.screenAndGridDims[1] = inputs.height;
    spatialParams.globals.screenAndGridDims[2] = probesX;
    spatialParams.globals.screenAndGridDims[3] = probesY;
    spatialParams.globals.filterAndHistory[0] = canReuseHistory ? 1u : 0u;
    spatialParams.globals.filterAndHistory[1] = inputs.frameIndex;
    spatialParams.globals.filterAndHistory[2] = 1u;
    rendercore::toGpuColumnMajor(invPrevViewProj, spatialParams.globals.invPrevViewProj);
    spatialParams.gUniformProbes = builder.createSRV(uniformProbes, uniformSrvDesc);

    rdg::RDGTextureHandle filteredAtlas = probeAtlas;
    for (UInt32 pass = 0u; pass < kScreenProbeFilterPassCount; ++pass)
    {
        spatialParams.globals.filterAndHistory[3] = 1u << pass;
        spatialParams.gProbeRadianceAtlas = filteredAtlas;
        filteredAtlas = builder.createTexture(
            "ScreenProbeFilteredAtlas", makeStorage2DDesc("ScreenProbeFilteredAtlas", atlasW, atlasH)
        );
        spatialParams.gFilteredProbeAtlas = builder.createUAV(filteredAtlas, tex2dUavDesc);
        static_cast<void>(rdg::addComputePass(
            builder,
            "ScreenProbeSpatialFilter",
            spatialParams,
            inputs.filterShader,
            rdg::RDGGroupCount{ probesX, probesY, 1u },
            rdg::RDGPassFlags::AsyncCompute
        ));
    }

    // Pass 4: Full-res bilateral probe interpolation + temporal reprojection filter.
    ScreenProbeInterpolateParams interpParams{};
    interpParams.globals = spatialParams.globals;
    interpParams.gSceneDepth = inputs.sceneDepth;
    interpParams.gWorldNormal = inputs.worldNormal;
    interpParams.gVelocity = inputs.velocity.isValid() ? inputs.velocity : inputs.worldNormal;
    interpParams.gUniformProbes = builder.createSRV(uniformProbes, uniformSrvDesc);
    interpParams.gFilteredProbeAtlas = filteredAtlas;
    interpParams.gPrevDiffuseGi = prevDiffuseGi;
    interpParams.gPrevSceneDepth = prevSceneDepth;
    interpParams.gOutDiffuseGi = builder.createUAV(diffuseGi, tex2dUavDesc);
    interpParams.gMetallicRoughness = inputs.metallicRoughness;
    interpParams.gPrevRoughSpecular = prevRoughSpecular;
    interpParams.gOutRoughSpecular = builder.createUAV(roughSpecular, tex2dUavDesc);

    static_cast<void>(rdg::addComputePass(
        builder,
        "ScreenProbeInterpolate",
        interpParams,
        inputs.interpolateShader,
        rdg::RDGGroupCount{ divideRoundUp(inputs.width, 8u), divideRoundUp(inputs.height, 8u), 1u },
        rdg::RDGPassFlags::AsyncCompute
    ));

    frameData.uniformProbes = uniformProbes;
    frameData.adaptiveProbes = adaptiveProbes;
    frameData.adaptiveCount = adaptiveCount;
    frameData.probeRadianceAtlas = probeAtlas;
    frameData.filteredProbeAtlas = filteredAtlas;
    frameData.indirectDiffuse = diffuseGi;
    frameData.roughSpecular = roughSpecular;
    frameData.probeGridX = probesX;
    frameData.probeGridY = probesY;
    frameData.hasValidHistory = history.hasValidHistory();
    static_cast<void>(builder.getBlackboard().create<ScreenProbeFrameData>(frameData));
    return frameData;
}

rdg::RDGTextureHandle addBentNormalAoPass(rdg::RDGBuilder& builder, const BentNormalAoInputs& inputs) noexcept
{
    const rdg::RDGTextureHandle bentNormalAo =
        builder.createTexture("BentNormalAO", makeStorage2DDesc("BentNormalAO", inputs.width, inputs.height));

    BentNormalAoParams params{};
    rendercore::toGpuColumnMajor(inputs.viewProj, params.globals.viewProj);
    rendercore::toGpuColumnMajor(inputs.invViewProj, params.globals.invViewProj);
    params.globals.params[0] = static_cast<Float32>(inputs.width);
    params.globals.params[1] = static_cast<Float32>(inputs.height);
    params.globals.params[2] = inputs.radius;
    params.globals.params[3] = inputs.intensity;
    params.gSceneDepth = inputs.sceneDepth;
    params.gBentNormalAoOut = builder.createUAV(bentNormalAo, makeTexture2DUavDesc());

    const UInt32 groupsX = (inputs.dispatchWork && inputs.width > 0u) ? divideRoundUp(inputs.width, 8u) : 0u;
    const UInt32 groupsY = (inputs.height > 0u) ? divideRoundUp(inputs.height, 8u) : 0u;
    static_cast<void>(rdg::addComputePass(
        builder,
        "ScreenSpaceBentNormalAO",
        params,
        inputs.shader,
        rdg::RDGGroupCount{ groupsX, groupsY, 1u },
        rdg::RDGPassFlags::AsyncCompute
    ));
    return bentNormalAo;
}

}   // namespace gp::renderer
