// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/sdf/GlobalSdfClipmap.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "resources/TextureCreateDesc.hpp"

namespace gp::renderer
{

namespace
{

[[nodiscard]] Clipmap3DDesc toClipmap3DDesc(const GlobalSdfClipmapDesc& desc) noexcept
{
    Clipmap3DDesc out{};
    out.resolution = desc.resolution;
    out.snapGranularity = desc.snapGranularity;
    out.levelCount = desc.levelCount;
    out.level0HalfExtent = desc.level0HalfExtent;
    out.extentScale = 2.0f;
    return out;
}

}   // namespace

GlobalSdfClipmap::GlobalSdfClipmap(const GlobalSdfClipmapDesc& desc) noexcept
    : m_clipmap(toClipmap3DDesc(desc))
{}

GlobalSdfClipmap::~GlobalSdfClipmap() noexcept
{
    release();
}

bool GlobalSdfClipmap::initialize() noexcept
{
    if (m_volumeTexture.isValid())
    {
        return true;
    }
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }

    const Clipmap3DDesc& desc = m_clipmap.getDesc();
    const Int32 res = static_cast<Int32>(desc.resolution);
    const Int32 stackedDepth = static_cast<Int32>(desc.resolution * desc.levelCount);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    m_volumeTexture = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create3D(
            "GlobalSdfClipmapVolume", res, res, stackedDepth, rhi::PixelFormat::R16_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    return m_volumeTexture.isValid();
}

void GlobalSdfClipmap::update(const math::Vector3F& focusPosition) noexcept
{
    m_clipmap.update(focusPosition);
}

void GlobalSdfClipmap::reset() noexcept
{
    m_clipmap.reset();
}

void GlobalSdfClipmap::release() noexcept
{
    m_volumeTexture.reset();
    m_clipmap.reset();
}

const Clipmap3D& GlobalSdfClipmap::getClipmap() const noexcept
{
    return m_clipmap;
}

rhi::resource::Texture* GlobalSdfClipmap::getVolumeTexture() const noexcept
{
    return m_volumeTexture.get();
}

}   // namespace gp::renderer
