// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/stochastic/StochasticLightingFrontEnd.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Shader parameter struct matching `StochasticTileClassify.hlsl:classifyAndDownsampleCS`.
GP_BEGIN_SHADER_PARAMS(StochasticTileClassifyParams)
GP_CONSTANTS(StochasticLightingParamsGpu, globals)
GP_SRV_TEXTURE(gSceneDepth)
GP_SRV_TEXTURE(gWorldNormal)
GP_UAV_TEXTURE(gOutDownsampledDepth)
GP_UAV_TEXTURE(gOutDownsampledNormal)
GP_UAV_BUFFER(gOutTileBitmask)
GP_UAV_BUFFER(gOutGiTileList)
GP_UAV_BUFFER(gOutReflectionTileList)
GP_UAV_BUFFER(gOutManyLightsTileList)
GP_UAV_BUFFER(gOutTileCounters)
GP_SRV_TEXTURE(gMetallicRoughness)
GP_END_SHADER_PARAMS()

}   // namespace

StochasticLightingHistory::~StochasticLightingHistory() noexcept
{
    release();
}

bool StochasticLightingHistory::ensureAllocated(const UInt32 fullWidth, const UInt32 fullHeight) noexcept
{
    UInt32 halfW = 1u;
    UInt32 halfH = 1u;
    computeStochasticDownsampledSize(fullWidth, fullHeight, halfW, halfH);

    if ((m_downsampledWidth == halfW) && (m_downsampledHeight == halfH) && m_downsampledDepth[0].isValid() &&
        m_downsampledDepth[1].isValid() && m_downsampledNormal[0].isValid() && m_downsampledNormal[1].isValid())
    {
        return true;
    }

    release();
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }

    using rhi::resource::TextureCreateDesc;
    using rhi::resource::TextureCreateFlags;
    constexpr TextureCreateFlags kFlags = TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    for (UInt32 slot = 0u; slot < 2u; ++slot)
    {
        m_downsampledDepth[slot] = cmdList.createTexture(
            TextureCreateDesc::create2D(
                (slot == 0u) ? "Stochastic.DownsampledDepth0" : "Stochastic.DownsampledDepth1",
                static_cast<Int32>(halfW),
                static_cast<Int32>(halfH),
                rhi::PixelFormat::R32_Float
            )
                .setFlags(kFlags)
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
        m_downsampledNormal[slot] = cmdList.createTexture(
            TextureCreateDesc::create2D(
                (slot == 0u) ? "Stochastic.DownsampledNormal0" : "Stochastic.DownsampledNormal1",
                static_cast<Int32>(halfW),
                static_cast<Int32>(halfH),
                rhi::PixelFormat::R16G16B16A16_Float
            )
                .setFlags(kFlags)
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
    }

    const bool ok = m_downsampledDepth[0].isValid() && m_downsampledDepth[1].isValid() &&
                    m_downsampledNormal[0].isValid() && m_downsampledNormal[1].isValid();
    if (ok)
    {
        m_downsampledWidth = halfW;
        m_downsampledHeight = halfH;
        m_writeSlot = 0u;
        m_hasValidHistory = false;
    }
    else
    {
        release();
    }
    return ok;
}

void StochasticLightingHistory::advanceFrame() noexcept
{
    m_writeSlot ^= 1u;
    m_hasValidHistory = true;
}

void StochasticLightingHistory::release() noexcept
{
    m_downsampledDepth[0].reset();
    m_downsampledDepth[1].reset();
    m_downsampledNormal[0].reset();
    m_downsampledNormal[1].reset();
    m_downsampledWidth = 0u;
    m_downsampledHeight = 0u;
    m_writeSlot = 0u;
    m_hasValidHistory = false;
}

rhi::resource::Texture* StochasticLightingHistory::getCurrentDepth() const noexcept
{
    return m_downsampledDepth[m_writeSlot].get();
}

rhi::resource::Texture* StochasticLightingHistory::getCurrentNormal() const noexcept
{
    return m_downsampledNormal[m_writeSlot].get();
}

rhi::resource::Texture* StochasticLightingHistory::getPreviousDepth() const noexcept
{
    return m_downsampledDepth[m_writeSlot ^ 1u].get();
}

rhi::resource::Texture* StochasticLightingHistory::getPreviousNormal() const noexcept
{
    return m_downsampledNormal[m_writeSlot ^ 1u].get();
}

bool StochasticLightingHistory::hasValidHistory() const noexcept
{
    return m_hasValidHistory;
}

UInt32 StochasticLightingHistory::getDownsampledWidth() const noexcept
{
    return m_downsampledWidth;
}

UInt32 StochasticLightingHistory::getDownsampledHeight() const noexcept
{
    return m_downsampledHeight;
}

UInt32 StochasticLightingHistory::getWriteSlot() const noexcept
{
    return m_writeSlot;
}

StochasticLightingFrameData getOrAddStochasticLightingFrontEndPass(
    rdg::RDGBuilder& builder, StochasticLightingHistory& history, const StochasticLightingFrontEndInputs& inputs
) noexcept
{
    // Idempotent per graph: GI, reflections, and many-lights all share the single classification pass.
    if (const StochasticLightingFrameData* const existing =
            builder.getBlackboard().tryGet<StochasticLightingFrameData>();
        (existing != nullptr) && existing->isValid())
    {
        return *existing;
    }

    if (!inputs.sceneDepth.isValid() || !inputs.worldNormal.isValid() || !inputs.metallicRoughness.isValid() ||
        !history.ensureAllocated(inputs.fullWidth, inputs.fullHeight))
    {
        return StochasticLightingFrameData{};
    }

    UInt32 tilesX = 1u;
    UInt32 tilesY = 1u;
    computeStochasticTileGridSize(inputs.fullWidth, inputs.fullHeight, tilesX, tilesY);
    const UInt32 totalTiles = gp::math::max(tilesX * tilesY, 1u);

    StochasticLightingFrameData frameData{};
    frameData.tileCountX = tilesX;
    frameData.tileCountY = tilesY;
    frameData.downsampledWidth = history.getDownsampledWidth();
    frameData.downsampledHeight = history.getDownsampledHeight();
    frameData.hasValidHistory = history.hasValidHistory();

    frameData.downsampledDepth = builder.importExternalTexture(
        "Stochastic.DownsampledDepth",
        history.getCurrentDepth(),
        rhi::sync::ResourceAccess::SRVCompute,
        rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.downsampledNormal = builder.importExternalTexture(
        "Stochastic.DownsampledNormal",
        history.getCurrentNormal(),
        rhi::sync::ResourceAccess::SRVCompute,
        rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.prevDownsampledDepth = builder.importExternalTexture(
        "Stochastic.PrevDownsampledDepth",
        history.getPreviousDepth(),
        rhi::sync::ResourceAccess::SRVCompute,
        rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.prevDownsampledNormal = builder.importExternalTexture(
        "Stochastic.PrevDownsampledNormal",
        history.getPreviousNormal(),
        rhi::sync::ResourceAccess::SRVCompute,
        rhi::sync::ResourceAccess::SRVCompute
    );

    rhi::resource::BufferDesc tileBufDesc{};
    tileBufDesc.size = totalTiles * sizeof(UInt32);
    tileBufDesc.stride = sizeof(UInt32);
    tileBufDesc.usage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                        rhi::resource::BufferUsageFlags::ShaderResource |
                        rhi::resource::BufferUsageFlags::UnorderedAccess;

    rhi::resource::BufferDesc counterBufDesc{};
    counterBufDesc.size = static_cast<UInt32>(StochasticTileCounterSlot::Count) * sizeof(UInt32);
    counterBufDesc.stride = sizeof(UInt32);
    counterBufDesc.usage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                           rhi::resource::BufferUsageFlags::ShaderResource |
                           rhi::resource::BufferUsageFlags::UnorderedAccess;

    frameData.tileBitmask = builder.createBuffer("Stochastic.TileBitmask", tileBufDesc);
    frameData.giTileList = builder.createBuffer("Stochastic.GiTileList", tileBufDesc);
    frameData.reflectionTileList = builder.createBuffer("Stochastic.ReflectionTileList", tileBufDesc);
    frameData.manyLightsTileList = builder.createBuffer("Stochastic.ManyLightsTileList", tileBufDesc);
    frameData.tileCounters = builder.createBuffer("Stochastic.TileCounters", counterBufDesc);

    rdg::addClearUavPass(builder, frameData.tileCounters, 0u);

    StochasticTileClassifyParams params{};
    params.globals.fullAndTileDims[0] = inputs.fullWidth;
    params.globals.fullAndTileDims[1] = inputs.fullHeight;
    params.globals.fullAndTileDims[2] = tilesX;
    params.globals.fullAndTileDims[3] = tilesY;
    params.globals.downsampledDimsAndCount[0] = frameData.downsampledWidth;
    params.globals.downsampledDimsAndCount[1] = frameData.downsampledHeight;
    params.globals.downsampledDimsAndCount[2] = totalTiles;
    params.globals.thresholds[0] = inputs.reflectionRoughnessThreshold;
    params.globals.thresholds[1] = 1e-6f;

    params.gSceneDepth = builder.createSRV(
        inputs.sceneDepth,
        rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipRange(0u, 1u)
            .asViewDesc()
    );
    params.gMetallicRoughness = builder.createSRV(
        inputs.metallicRoughness,
        rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipRange(0u, 1u)
            .asViewDesc()
    );
    params.gWorldNormal = builder.createSRV(
        inputs.worldNormal,
        rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipRange(0u, 1u)
            .asViewDesc()
    );
    params.gOutDownsampledDepth = builder.createUAV(
        frameData.downsampledDepth,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    params.gOutDownsampledNormal = builder.createUAV(
        frameData.downsampledNormal,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::ViewDesc tileUavDesc = rhi::view::ViewDesc::createBufferUAV()
                                                .setType(rhi::view::BufferViewType::Structured)
                                                .setStride(sizeof(UInt32))
                                                .setNumElements(totalTiles)
                                                .asViewDesc();
    params.gOutTileBitmask = builder.createUAV(frameData.tileBitmask, tileUavDesc);
    params.gOutGiTileList = builder.createUAV(frameData.giTileList, tileUavDesc);
    params.gOutReflectionTileList = builder.createUAV(frameData.reflectionTileList, tileUavDesc);
    params.gOutManyLightsTileList = builder.createUAV(frameData.manyLightsTileList, tileUavDesc);
    params.gOutTileCounters = builder.createUAV(
        frameData.tileCounters,
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(static_cast<UInt32>(StochasticTileCounterSlot::Count))
            .asViewDesc()
    );

    const rdg::RDGGroupCount groups{ tilesX, tilesY, 1u };
    static_cast<void>(rdg::addComputePass(builder, "StochasticTileClassify", params, inputs.classifyShader, groups));

    StochasticLightingFrameData& published = builder.getBlackboard().create<StochasticLightingFrameData>();
    published = frameData;
    history.advanceFrame();
    return frameData;
}

}   // namespace gp::renderer
