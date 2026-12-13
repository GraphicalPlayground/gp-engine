// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/TextureUpload.hpp"
#include "commands/CommandListImmediate.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/TextureInitializer.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Largest `depthOrArraySize` the RHI can store (`TextureDesc::depth` / `arraySize` are 16-bit).
constexpr UInt32 kMaxDepthOrArraySize = 0xFFFFu;

/// @brief Largest width or height the RHI can store (`TextureDesc::extent` is signed 32-bit).
constexpr UInt32 kMaxExtent = 0x7FFFFFFFu;

/// @brief Number of faces of a cube texture.
constexpr UInt32 kCubeFaceCount = 6u;

/// @brief Maps a cooked dimension to the RHI one.
/// @param[in] dimension Cooked dimension, already validated.
/// @return The matching RHI dimension.
[[nodiscard]] rhi::resource::TextureDimension toRhiDimension(const rendercore::TextureDimension dimension) noexcept
{
    switch (dimension)
    {
    case rendercore::TextureDimension::Texture2DArray:
        return rhi::resource::TextureDimension::Texture2DArray;
    case rendercore::TextureDimension::Texture3D:
        return rhi::resource::TextureDimension::Texture3D;
    case rendercore::TextureDimension::TextureCube:
        return rhi::resource::TextureDimension::TextureCube;
    case rendercore::TextureDimension::Texture2D:
    default:
        break;
    }
    return rhi::resource::TextureDimension::Texture2D;
}

/// @brief Writes one layer (array slice or cube face) of a mip through a write-only lock.
/// @param[in,out] cmdList Immediate command list.
/// @param[in] texture Target 2D array or cube texture.
/// @param[in] dimension Its cooked dimension, which picks the lock addressing.
/// @param[in] mipIndex Mip to write.
/// @param[in] layer Layer (or face) to write.
/// @param[in] region Shape of the mip.
/// @param[in] source First byte of the layer, `region.slicePitch` bytes.
/// @return True if the lock mapped enough memory and the layer was copied.
[[nodiscard]] bool uploadLayer(
    rhi::command::CommandListImmediate& cmdList,
    rhi::resource::Texture* const texture,
    const rendercore::TextureDimension dimension,
    const UInt32 mipIndex,
    const UInt32 layer,
    const TextureMipRegion& region,
    const UInt8* const source
) noexcept
{
    const rhi::resource::TextureLockArgs args =
        (dimension == rendercore::TextureDimension::TextureCube)
            ? rhi::resource::TextureLockArgs::lockCubeFace(
                  texture,
                  static_cast<rhi::resource::CubeFace>(layer),
                  0u,
                  mipIndex,
                  rhi::resource::ResourceLockMode::WriteOnly
              )
            : rhi::resource::TextureLockArgs::lock2DArray(
                  texture, layer, mipIndex, rhi::resource::ResourceLockMode::WriteOnly
              );

    const rhi::resource::TextureLockResult lock = cmdList.lockTexture(args);
    const UInt64 requiredBytes =
        static_cast<UInt64>(lock.stride) * (region.rowCount - 1u) + static_cast<UInt64>(region.rowPitch);
    const bool isMapped = lock.data != nullptr && lock.stride >= region.rowPitch && lock.byteCount >= requiredBytes;
    if (isMapped)
    {
        UInt8* const destination = static_cast<UInt8*>(lock.data);
        for (UInt32 row = 0u; row < region.rowCount; ++row)
        {
            gp::memory::copyMemory(
                destination + static_cast<UInt64>(row) * lock.stride,
                source + static_cast<UInt64>(row) * region.rowPitch,
                region.rowPitch
            );
        }
    }
    cmdList.unlockTexture(args);   // Always pair the lock, even when nothing was written.
    return isMapped;
}

}   // namespace

bool isValidTextureLayout(const rendercore::TextureLayoutHeader& layout) noexcept
{
    if (layout.format == math::PixelFormat::Unknown || !math::isValidPixelFormat(layout.format) || layout.width == 0u ||
        layout.height == 0u || layout.width > kMaxExtent || layout.height > kMaxExtent ||
        layout.depthOrArraySize == 0u || layout.depthOrArraySize > kMaxDepthOrArraySize)
    {
        return false;
    }

    switch (layout.dimension)
    {
    case rendercore::TextureDimension::Texture2D:
        if (layout.depthOrArraySize != 1u)
        {
            return false;
        }
        break;
    case rendercore::TextureDimension::TextureCube:
        if (layout.depthOrArraySize != kCubeFaceCount || layout.width != layout.height)
        {
            return false;
        }
        break;
    case rendercore::TextureDimension::Texture2DArray:
    case rendercore::TextureDimension::Texture3D:
        break;
    default:
        return false;   // A serialized value no renderer version knows.
    }

    const UInt32 fullMipCount =
        rendercore::computeFullMipCount(layout.dimension, layout.width, layout.height, layout.depthOrArraySize);
    return layout.mipCount != 0u && layout.mipCount <= fullMipCount;
}

bool isValidTextureUpload(const TextureUploadDesc& desc) noexcept
{
    const rendercore::TextureLayoutHeader& layout = desc.layout;
    if (!isValidTextureLayout(layout) || desc.mips.size() != layout.mipCount)
    {
        return false;
    }

    for (UInt32 mip = 0u; mip < layout.mipCount; ++mip)
    {
        const gp::USize size = desc.mips[mip].size();
        if (size != 0u && size != rendercore::computeMipByteSize(layout, mip))
        {
            return false;
        }
    }
    return true;
}

TextureMipRegion computeTextureMipRegion(const rendercore::TextureLayoutHeader& layout, const UInt32 mipIndex) noexcept
{
    const UInt32 shift = math::min(mipIndex, 31u);
    const bool isVolume = layout.dimension == rendercore::TextureDimension::Texture3D;

    TextureMipRegion region{};
    region.width = math::max(layout.width >> shift, 1u);
    region.height = math::max(layout.height >> shift, 1u);
    region.depth = isVolume ? math::max(layout.depthOrArraySize >> shift, 1u) : 1u;
    region.layerCount = isVolume ? 1u : layout.depthOrArraySize;

    const math::PixelFormatInfo& info = math::getPixelFormatInfo(layout.format);
    region.rowPitch = static_cast<UInt32>(info.getBlockCountForWidth(region.width) * info.blockBytes);
    region.rowCount = static_cast<UInt32>(info.getBlockCountForHeight(region.height));
    region.slicePitch = static_cast<UInt64>(region.rowPitch) * region.rowCount;
    return region;
}

rhi::resource::TextureCreateDesc
    makeTextureCreateDesc(const gp::StringView debugName, const rendercore::TextureLayoutHeader& layout) noexcept
{
    rhi::resource::TextureCreateFlags flags = rhi::resource::TextureCreateFlags::ShaderResource;
    if ((layout.flags & rendercore::TextureLayoutFlags::SRGB) != rendercore::TextureLayoutFlags::None)
    {
        flags = flags | rhi::resource::TextureCreateFlags::SRGB;
    }

    rhi::resource::TextureCreateDesc desc =
        rhi::resource::TextureCreateDesc::create(debugName, toRhiDimension(layout.dimension))
            .setExtent(static_cast<Int32>(layout.width), static_cast<Int32>(layout.height))
            .setFormat(layout.format)
            .setNumMips(layout.mipCount)
            .setFlags(flags)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphics);
    if (layout.dimension == rendercore::TextureDimension::Texture3D)
    {
        desc.setDepth(static_cast<UInt16>(layout.depthOrArraySize));
    }
    else if (layout.dimension == rendercore::TextureDimension::Texture2DArray)
    {
        desc.setArraySize(static_cast<UInt16>(layout.depthOrArraySize));
    }
    return desc;
}

bool recordTextureMipUpload(
    rhi::command::CommandListImmediate& cmdList,
    rhi::resource::Texture* const texture,
    const rendercore::TextureLayoutHeader& layout,
    const UInt32 mipIndex,
    const gp::ConstVectorView<UInt8> bytes
) noexcept
{
    if (texture == nullptr || mipIndex >= layout.mipCount ||
        bytes.size() != rendercore::computeMipByteSize(layout, mipIndex))
    {
        return false;
    }

    const TextureMipRegion region = computeTextureMipRegion(layout, mipIndex);
    switch (layout.dimension)
    {
    case rendercore::TextureDimension::Texture2D:
        cmdList.updateTexture2D(
            texture,
            mipIndex,
            rhi::resource::UpdateTextureRegion2D(0u, 0u, 0, 0, region.width, region.height),
            region.rowPitch,
            bytes.data()
        );
        return true;
    case rendercore::TextureDimension::Texture3D:
        cmdList.updateTexture3D(
            texture,
            mipIndex,
            rhi::resource::UpdateTextureRegion3D(0u, 0u, 0u, 0, 0, 0, region.width, region.height, region.depth),
            region.rowPitch,
            static_cast<UInt32>(region.slicePitch),
            bytes.data()
        );
        return true;
    case rendercore::TextureDimension::Texture2DArray:
    case rendercore::TextureDimension::TextureCube:
        for (UInt32 layer = 0u; layer < region.layerCount; ++layer)
        {
            const UInt8* const source = bytes.data() + static_cast<UInt64>(layer) * region.slicePitch;
            if (!uploadLayer(cmdList, texture, layout.dimension, mipIndex, layer, region, source))
            {
                return false;
            }
        }
        return true;
    default:
        break;
    }
    return false;
}

}   // namespace gp::renderer
