// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/radiancecache/RadianceCache.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/RDGEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

constexpr rhi::resource::TextureCreateFlags kAtlasFlags =
    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

GP_BEGIN_SHADER_PARAMS(RadianceCacheTraceParams)
GP_CONSTANTS(RadianceCacheParamsGpu, globals)
GP_UAV_TEXTURE(gProbeRadianceAtlas)
GP_END_SHADER_PARAMS()

[[nodiscard]] Clipmap3DDesc toClipmapDesc(const RadianceCacheDesc& desc) noexcept
{
    Clipmap3DDesc cm{};
    cm.resolution = math::clamp(desc.gridResolution, 4u, 32u);
    cm.levelCount = math::clamp(desc.levelCount, 1u, kRadianceCacheMaxLevels);
    cm.level0HalfExtent = math::max(desc.baseHalfExtent, 2.0f);
    cm.extentScale = math::max(desc.extentScale, 1.5f);
    cm.snapGranularity = 1u;
    return cm;
}

}   // namespace

RadianceCache::RadianceCache(const RadianceCacheDesc& desc) noexcept
    : m_desc(desc)
    , m_clipmap(toClipmapDesc(desc))
{
    const UInt32 res = m_clipmap.getDesc().resolution;
    m_atlasProbesX = res * res;
    m_atlasProbesY = res * m_clipmap.getLevelCount();
}

RadianceCache::~RadianceCache() noexcept
{
    release();
}

void RadianceCache::configure(const RadianceCacheDesc& desc) noexcept
{
    release();
    m_desc = desc;
    m_clipmap.configure(toClipmapDesc(desc));
    const UInt32 res = m_clipmap.getDesc().resolution;
    m_atlasProbesX = res * res;
    m_atlasProbesY = res * m_clipmap.getLevelCount();
}

void RadianceCache::update(const math::Vector3F& cameraPosition, const UInt32 frameIndex) noexcept
{
    m_frameIndex = frameIndex;
    m_clipmap.update(cameraPosition);
    static_cast<void>(ensureAtlasAllocated());
}

void RadianceCache::release() noexcept
{
    m_probeRadianceAtlas.reset();
    m_clipmap.reset();
    m_frameIndex = 0u;
}

const Clipmap3D& RadianceCache::getClipmap() const noexcept
{
    return m_clipmap;
}

rhi::resource::Texture* RadianceCache::getProbeRadianceAtlas() const noexcept
{
    return m_probeRadianceAtlas.get();
}

RadianceCacheParamsGpu RadianceCache::buildGpuParams(
    const Float32 skyRadiance[3], const Float32 groundRadiance[3], const Float32 temporalBlend
) const noexcept
{
    RadianceCacheParamsGpu params{};
    const gp::ConstVectorView<Clipmap3DLevelGpuData> levels = m_clipmap.getAllLevelGpuData();
    const UInt32 copyCount = math::min(static_cast<UInt32>(levels.size()), kRadianceCacheMaxLevels);
    for (UInt32 i = 0u; i < copyCount; ++i)
    {
        params.levels[i] = levels[i];
    }
    params.gridAndFrame[0] = m_clipmap.getDesc().resolution;
    params.gridAndFrame[1] = m_clipmap.getLevelCount();
    params.gridAndFrame[2] = m_atlasProbesX;
    params.gridAndFrame[3] = m_frameIndex;
    params.skyAndBlend[0] = skyRadiance[0];
    params.skyAndBlend[1] = skyRadiance[1];
    params.skyAndBlend[2] = skyRadiance[2];
    params.skyAndBlend[3] = temporalBlend;
    params.groundRadiance[0] = groundRadiance[0];
    params.groundRadiance[1] = groundRadiance[1];
    params.groundRadiance[2] = groundRadiance[2];
    return params;
}

void RadianceCache::getAtlasProbeGrid(UInt32& outProbesX, UInt32& outProbesY) const noexcept
{
    outProbesX = m_atlasProbesX;
    outProbesY = m_atlasProbesY;
}

UInt32 RadianceCache::getUpdatedProbeCount() const noexcept
{
    return static_cast<UInt32>(m_clipmap.getStats().updatedVoxelsThisFrame);
}

bool RadianceCache::ensureAtlasAllocated() noexcept
{
    if (m_probeRadianceAtlas.isValid())
    {
        return true;
    }
    if (!rhi::hasValidDynamicRHI() || m_atlasProbesX == 0u || m_atlasProbesY == 0u)
    {
        return false;
    }

    const Int32 atlasW = static_cast<Int32>(m_atlasProbesX * kRadianceCacheProbeOctRes);
    const Int32 atlasH = static_cast<Int32>(m_atlasProbesY * kRadianceCacheProbeOctRes);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    m_probeRadianceAtlas = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "RadianceCache.ProbeAtlas", atlasW, atlasH, rhi::PixelFormat::R16G16B16A16_Float
        )
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    return m_probeRadianceAtlas.isValid();
}

RadianceCacheFrameData addRadianceCacheUpdatePass(
    rdg::RDGBuilder& builder, RadianceCache& cache, const RadianceCacheUpdateInputs& inputs
) noexcept
{
    RadianceCacheFrameData frameData{};
    rhi::resource::Texture* const atlasTex = cache.getProbeRadianceAtlas();
    if (atlasTex == nullptr)
    {
        return frameData;
    }

    UInt32 probesX = 0u;
    UInt32 probesY = 0u;
    cache.getAtlasProbeGrid(probesX, probesY);

    const rdg::RDGTextureHandle atlasHandle = builder.importExternalTexture(
        "RadianceCacheProbeAtlas",
        atlasTex,
        rhi::sync::ResourceAccess::SRVCompute,
        rhi::sync::ResourceAccess::SRVCompute
    );

    const RadianceCacheParamsGpu gpuParams =
        cache.buildGpuParams(inputs.skyRadiance, inputs.groundRadiance, inputs.temporalBlend);

    RadianceCacheTraceParams traceParams{};
    traceParams.globals = gpuParams;
    traceParams.gProbeRadianceAtlas = builder.createUAV(
        atlasHandle,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    static_cast<void>(rdg::addComputePass(
        builder,
        "RadianceCacheTrace",
        traceParams,
        inputs.traceShader,
        rdg::RDGGroupCount{ probesX, probesY, 1u },
        rdg::RDGPassFlags::AsyncCompute
    ));

    frameData.probeRadianceAtlas = atlasHandle;
    frameData.gridResolution = cache.getClipmap().getDesc().resolution;
    frameData.levelCount = cache.getClipmap().getLevelCount();
    frameData.atlasProbesX = probesX;
    frameData.updatedProbesThisFrame = cache.getUpdatedProbeCount();
    frameData.gpuParams = gpuParams;
    static_cast<void>(builder.getBlackboard().create<RadianceCacheFrameData>(frameData));
    return frameData;
}

}   // namespace gp::renderer
