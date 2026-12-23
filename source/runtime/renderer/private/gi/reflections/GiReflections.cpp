// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/reflections/GiReflections.hpp"
#include "atmosphere/AtmospherePasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/RDGEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

constexpr rhi::resource::TextureCreateFlags kReflTexFlags =
    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

[[nodiscard]] constexpr UInt32 divideRoundUp(const UInt32 n, const UInt32 d) noexcept
{
    return (n + d - 1u) / d;
}

[[nodiscard]] rhi::resource::TextureCreateDesc
    makeRefl2DDesc(const char* const name, const UInt32 width, const UInt32 height) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(
               name, static_cast<Int32>(width), static_cast<Int32>(height), rhi::PixelFormat::R16G16B16A16_Float
    )
        .setFlags(kReflTexFlags)
        .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
}

[[nodiscard]] rhi::view::ViewDesc makeReflUavDesc() noexcept
{
    return rhi::view::ViewDesc::createTextureUAV()
        .setDimension(rhi::resource::TextureDimension::Texture2D)
        .setMipLevel(0u)
        .asViewDesc();
}

[[nodiscard]] rhi::view::ViewDesc makeReflStructuredSrvDesc(const UInt32 stride, const UInt32 count) noexcept
{
    return rhi::view::ViewDesc::createBufferSRV()
        .setType(rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

GP_BEGIN_SHADER_PARAMS(GiReflectionTraceParams)
GP_CONSTANTS(GiReflectionTraceParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gWorldNormal)
GP_TEXTURE(gMetallicRoughness)
GP_TEXTURE(gSceneColorPrev)
GP_UAV_TEXTURE(gRawReflections)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gMaterialTable)
GP_SAMPLER(gLinearClampSampler)
GP_SRV_BUFFER(gStochasticTileBitmask)
GP_TEXTURE(gGlobalSdfVolume)
GP_SRV_BUFFER(gSurfaceCacheCards)
GP_TEXTURE(gSurfaceCacheLighting)
GP_SAMPLER(gLinearWrapSampler)
GP_TEXTURE(gPrevSceneDepth)
GP_SRV_BUFFER(gLights)
GP_SRV_BUFFER(gEmissiveDraws)
GP_TEXTURE(gSkyIBL)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(GiReflectionDenoiseParams)
GP_CONSTANTS(GiReflectionDenoiseParamsGpu, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gWorldNormal)
GP_TEXTURE(gMetallicRoughness)
GP_TEXTURE(gVelocity)
GP_TEXTURE(gRawReflections)
GP_TEXTURE(gPrevReflections)
GP_UAV_TEXTURE(gOutReflections)
GP_TEXTURE(gPrevSceneDepth)
GP_END_SHADER_PARAMS()

}   // namespace

GiReflectionsHistory::~GiReflectionsHistory() noexcept
{
    release();
}

bool GiReflectionsHistory::ensureAllocated(const UInt32 width, const UInt32 height) noexcept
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
    m_history[0] = cmdList.createTexture(makeRefl2DDesc("GiReflectionsHistory0", width, height));
    m_history[1] = cmdList.createTexture(makeRefl2DDesc("GiReflectionsHistory1", width, height));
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

void GiReflectionsHistory::advanceFrame() noexcept
{
    if (m_history[0].isValid() && m_history[1].isValid())
    {
        m_writeSlot ^= 1u;
        m_hasValidHistory = true;
    }
}

void GiReflectionsHistory::release() noexcept
{
    m_history[0].reset();
    m_history[1].reset();
    m_fallbackClampSampler.reset();
    m_fallbackWrapSampler.reset();
    m_width = 0u;
    m_height = 0u;
    m_writeSlot = 0u;
    m_hasValidHistory = false;
}

rhi::resource::Texture* GiReflectionsHistory::getCurrentTexture() const noexcept
{
    return m_history[m_writeSlot].get();
}

rhi::resource::Texture* GiReflectionsHistory::getPreviousTexture() const noexcept
{
    return m_history[1u - m_writeSlot].get();
}

bool GiReflectionsHistory::hasValidHistory() const noexcept
{
    return m_hasValidHistory;
}

rhi::pipeline::SamplerState* GiReflectionsHistory::getFallbackClampSampler() const noexcept
{
    return m_fallbackClampSampler.get();
}

rhi::pipeline::SamplerState* GiReflectionsHistory::getFallbackWrapSampler() const noexcept
{
    return m_fallbackWrapSampler.get();
}

GiReflectionsFrameData addGiReflectionsPasses(
    rdg::RDGBuilder& builder, GiReflectionsHistory& history, const GiReflectionsInputs& inputs
) noexcept
{
    GiReflectionsFrameData frameData{};
    if (!inputs.sceneDepth.isValid() || !inputs.worldNormal.isValid() || !inputs.metallicRoughness.isValid() ||
        inputs.width == 0u || inputs.height == 0u)
    {
        return frameData;
    }

    const bool hasPersistent = history.ensureAllocated(inputs.width, inputs.height);
    const rdg::RDGTextureHandle rawReflections =
        builder.createTexture("GiReflectionsRaw", makeRefl2DDesc("GiReflectionsRaw", inputs.width, inputs.height));

    rdg::RDGTextureHandle outReflections{};
    rdg::RDGTextureHandle prevReflections{};
    if (hasPersistent)
    {
        outReflections = builder.importExternalTexture(
            "GiReflectionsDenoised",
            history.getCurrentTexture(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        prevReflections = builder.importExternalTexture(
            "PrevGiReflectionsDenoised",
            history.getPreviousTexture(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
    }
    else
    {
        outReflections = builder.createTexture(
            "GiReflectionsDenoised", makeRefl2DDesc("GiReflectionsDenoised", inputs.width, inputs.height)
        );
        prevReflections = builder.createTexture(
            "PrevGiReflectionsDenoised", makeRefl2DDesc("PrevGiReflectionsDenoised", inputs.width, inputs.height)
        );
    }

    const rdg::RDGGroupCount groups{ divideRoundUp(inputs.width, 8u), divideRoundUp(inputs.height, 8u), 1u };
    const rhi::view::ViewDesc uavDesc = makeReflUavDesc();

    // Pass 1: Mirror & GGX glossy reflection trace.
    GiReflectionTraceParams traceParams{};
    const rdg::RDGTextureHandle prevSceneDepth =
        inputs.prevSceneDepth.isValid() ? inputs.prevSceneDepth : inputs.sceneDepth;
    rendercore::toGpuColumnMajor(inputs.viewProj, traceParams.globals.viewProj);
    rendercore::toGpuColumnMajor(inputs.invViewProj, traceParams.globals.invViewProj);
    rendercore::toGpuColumnMajor(
        inputs.hasPrevViewProj ? inputs.prevViewProj : inputs.viewProj, traceParams.globals.prevViewProj
    );
    traceParams.globals.cameraPosAndMaxT[0] = inputs.cameraPosition.x;
    traceParams.globals.cameraPosAndMaxT[1] = inputs.cameraPosition.y;
    traceParams.globals.cameraPosAndMaxT[2] = inputs.cameraPosition.z;
    traceParams.globals.cameraPosAndMaxT[3] = inputs.maxTraceDistance;
    traceParams.globals.dimsAndFrame[0] = inputs.width;
    traceParams.globals.dimsAndFrame[1] = inputs.height;
    traceParams.globals.dimsAndFrame[2] = inputs.frameIndex;
    traceParams.globals.dimsAndFrame[3] = inputs.tlasIndex;
    traceParams.globals.skyAndRoughness[0] = inputs.skyRadiance[0];
    traceParams.globals.skyAndRoughness[1] = inputs.skyRadiance[1];
    traceParams.globals.skyAndRoughness[2] = inputs.skyRadiance[2];
    traceParams.globals.skyAndRoughness[3] = inputs.maxRoughness;
    traceParams.globals.sunDirection[0] = inputs.sunDirection[0];
    traceParams.globals.sunDirection[1] = inputs.sunDirection[1];
    traceParams.globals.sunDirection[2] = inputs.sunDirection[2];
    traceParams.globals.sunIrradiance[0] = inputs.sunIrradiance[0];
    traceParams.globals.sunIrradiance[1] = inputs.sunIrradiance[1];
    traceParams.globals.sunIrradiance[2] = inputs.sunIrradiance[2];
    traceParams.globals.sunDirection[3] = inputs.prevInvPreExposure;
    traceParams.globals.sunIrradiance[3] = inputs.maxRayRadiance;
    gp::memory::copyMemory(traceParams.globals.groundRadiance, inputs.groundRadiance, sizeof(inputs.groundRadiance));
    const bool useTileBitmask =
        inputs.stochasticTileBitmask.isValid() && inputs.stochasticTileCountX > 0u && inputs.stochasticTileCountY > 0u;
    const bool hasGlobalSdf = inputs.globalSdfAtlas.isValid() && inputs.sdfLevelCount > 0u;
    const bool hasSurfaceCache =
        inputs.surfaceCacheCards.isValid() && inputs.surfaceCacheAtlas.isValid() && inputs.surfaceCacheCardCount > 0u;

    traceParams.globals.sceneCounts[0] = inputs.instanceCapacity;
    traceParams.globals.sceneCounts[1] = inputs.materialCapacity;
    traceParams.globals.sceneCounts[2] = useTileBitmask ? inputs.stochasticTileCountX : 0u;
    traceParams.globals.sceneCounts[3] = useTileBitmask ? inputs.stochasticTileCountY : 0u;
    traceParams.globals.geometryPool = inputs.geometryPool;
    traceParams.globals.sdfAndScParams[0] = hasGlobalSdf ? math::min(inputs.sdfLevelCount, kClipmap3DMaxLevels) : 0u;
    traceParams.globals.sdfAndScParams[1] = hasSurfaceCache ? inputs.surfaceCacheCardCount : 0u;
    traceParams.globals.sdfAndScParams[2] = 32u;
    for (UInt32 lv = 0u; lv < kClipmap3DMaxLevels; ++lv)
    {
        traceParams.globals.sdfLevels[lv] = inputs.sdfLevels[lv];
    }
    traceParams.gSceneDepth = inputs.sceneDepth;
    traceParams.gWorldNormal = inputs.worldNormal;
    traceParams.gMetallicRoughness = inputs.metallicRoughness;
    traceParams.gPrevSceneDepth = prevSceneDepth;
    traceParams.gSceneColorPrev = inputs.sceneColorPrev.isValid() ? inputs.sceneColorPrev : prevReflections;
    traceParams.gRawReflections = builder.createUAV(rawReflections, uavDesc);
    if (inputs.instanceData.isValid() && inputs.worldFromLocal.isValid() && inputs.materialTable.isValid())
    {
        traceParams.gInstanceData = builder.createSRV(
            inputs.instanceData,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(GpuScene::getStride(GpuSceneBuffer::InstanceData))
                .setNumElements(inputs.instanceCapacity)
                .asViewDesc()
        );
        traceParams.gWorldFromLocal = builder.createSRV(
            inputs.worldFromLocal,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal))
                .setNumElements(inputs.instanceCapacity)
                .asViewDesc()
        );
        traceParams.gMaterialTable = builder.createSRV(
            inputs.materialTable,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<UInt32>(sizeof(GpuMaterial)))
                .setNumElements(inputs.materialCapacity)
                .asViewDesc()
        );
    }
    traceParams.globals.rayLightParams[0] = inputs.rayLights.firstLocalLight;
    traceParams.globals.rayLightParams[1] = inputs.rayLights.localLightCount;
    traceParams.globals.rayLightParams[2] = inputs.rayLights.emissiveDrawCount;
    traceParams.globals.rayLightParams[3] = inputs.rayLights.sky.isValid() ? kSkyCaptureQuadrantSize : 0u;
    traceParams.gSkyIBL = inputs.rayLights.sky.isValid() ? inputs.rayLights.sky : inputs.sceneDepth;
    if (inputs.rayLights.isValid())
    {
        traceParams.gLights = builder.createSRV(
            inputs.rayLights.lights,
            makeReflStructuredSrvDesc(
                static_cast<UInt32>(sizeof(GpuLight)),
                math::max(inputs.rayLights.firstLocalLight + inputs.rayLights.localLightCount, 1u)
            )
        );
        traceParams.gEmissiveDraws = builder.createSRV(
            inputs.rayLights.emissiveDraws,
            makeReflStructuredSrvDesc(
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

    constexpr rhi::resource::BufferUsageFlags kDummyBufFlags = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                               rhi::resource::BufferUsageFlags::ShaderResource |
                                                               rhi::resource::BufferUsageFlags::UnorderedAccess;
    rdg::RDGBufferHandle tileBitmaskBuf = inputs.stochasticTileBitmask;
    UInt32 tileBitmaskCount = inputs.stochasticTileCountX * inputs.stochasticTileCountY;
    if (!useTileBitmask)
    {
        rhi::resource::BufferDesc dummyTileDesc{};
        dummyTileDesc.size = static_cast<UInt32>(sizeof(UInt32));
        dummyTileDesc.stride = static_cast<UInt32>(sizeof(UInt32));
        dummyTileDesc.usage = kDummyBufFlags;
        tileBitmaskBuf = builder.createBuffer("GiReflDummyTileMask", dummyTileDesc);
        tileBitmaskCount = 1u;
    }
    traceParams.gStochasticTileBitmask = builder.createSRV(
        tileBitmaskBuf,
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<UInt32>(sizeof(UInt32)))
            .setNumElements(tileBitmaskCount)
            .asViewDesc()
    );
    traceParams.gSurfaceCacheLighting = hasSurfaceCache ? inputs.surfaceCacheAtlas : prevReflections;
    if (hasSurfaceCache)
    {
        traceParams.gSurfaceCacheCards = builder.createSRV(
            inputs.surfaceCacheCards,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<UInt32>(sizeof(SurfaceCacheCardGpu)))
                .setNumElements(inputs.surfaceCacheCardCount)
                .asViewDesc()
        );
    }
    else
    {
        rhi::resource::BufferDesc dummyCardsDesc{};
        dummyCardsDesc.size = static_cast<UInt32>(sizeof(SurfaceCacheCardGpu));
        dummyCardsDesc.stride = static_cast<UInt32>(sizeof(SurfaceCacheCardGpu));
        dummyCardsDesc.usage = kDummyBufFlags;
        const rdg::RDGBufferHandle dummyCards = builder.createBuffer("GiReflDummyScCards", dummyCardsDesc);
        traceParams.gSurfaceCacheCards = builder.createSRV(
            dummyCards,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<UInt32>(sizeof(SurfaceCacheCardGpu)))
                .setNumElements(1u)
                .asViewDesc()
        );
    }
    if (hasGlobalSdf)
    {
        traceParams.gGlobalSdfVolume = inputs.globalSdfAtlas;
    }
    else
    {
        traceParams.gGlobalSdfVolume = builder.createTexture(
            "GiReflDummySdf3D",
            rhi::resource::TextureCreateDesc::create3D("GiReflDummySdf3D", 1, 1, 1, rhi::PixelFormat::R16_Float)
                .setFlags(kReflTexFlags)
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
    }

    static_cast<void>(rdg::addComputePass(
        builder, "GiReflectionTrace", traceParams, inputs.traceShader, groups, rdg::RDGPassFlags::AsyncCompute
    ));

    // Pass 2: Spatiotemporal reflection denoiser (sharp mirror pass-through + glossy bilateral temporal filter).
    GiReflectionDenoiseParams denoiseParams{};
    denoiseParams.globals.dimsAndHistory[0] = inputs.width;
    denoiseParams.globals.dimsAndHistory[1] = inputs.height;
    // A camera cut or a missing depth leaves nothing to check the history against, so it is not used.
    denoiseParams.globals.dimsAndHistory[2] =
        (history.hasValidHistory() && inputs.hasPrevViewProj && inputs.prevSceneDepth.isValid()) ? 1u : 0u;
    rendercore::toGpuColumnMajor(inputs.invViewProj, denoiseParams.globals.invViewProj);
    rendercore::toGpuColumnMajor(
        inputs.hasPrevViewProj ? inputs.prevViewProj.inversed() : inputs.invViewProj,
        denoiseParams.globals.invPrevViewProj
    );
    denoiseParams.globals.dimsAndHistory[3] = inputs.frameIndex;
    denoiseParams.globals.filterParams[3] = inputs.maxRoughness;
    denoiseParams.gSceneDepth = inputs.sceneDepth;
    denoiseParams.gWorldNormal = inputs.worldNormal;
    denoiseParams.gMetallicRoughness = inputs.metallicRoughness;
    denoiseParams.gVelocity = inputs.velocity.isValid() ? inputs.velocity : inputs.worldNormal;
    denoiseParams.gRawReflections = rawReflections;
    denoiseParams.gPrevReflections = prevReflections;
    denoiseParams.gPrevSceneDepth = prevSceneDepth;
    denoiseParams.gOutReflections = builder.createUAV(outReflections, uavDesc);

    static_cast<void>(rdg::addComputePass(
        builder, "GiReflectionDenoise", denoiseParams, inputs.denoiseShader, groups, rdg::RDGPassFlags::AsyncCompute
    ));

    frameData.rawReflections = rawReflections;
    frameData.denoisedReflections = outReflections;
    frameData.hasValidHistory = history.hasValidHistory();
    static_cast<void>(builder.getBlackboard().create<GiReflectionsFrameData>(frameData));
    return frameData;
}

}   // namespace gp::renderer
