// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/color/PixelFormat.hpp"
#include "maths/color/PixelFormatEnums.hpp"
#include "templates/Enums.hpp"
#include <bit>
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Shape of a cooked texture.
/// @note Serialized; mapped to `rhi::resource::TextureDimension` by the renderer (`rendercore` never sees the RHI).
enum class TextureDimension : UInt8
{
    Texture2D = 0,        //<! One 2D image; `depthOrArraySize` is 1.
    Texture2DArray = 1,   //<! `depthOrArraySize` 2D layers sharing one mip chain length.
    Texture3D = 2,        //<! Volume; `depthOrArraySize` is the depth and is halved per mip.
    TextureCube = 3       //<! Six 2D faces; `depthOrArraySize` is 6.
};

/// @brief What a texture is sampled as; drives the cooker's mip filter and block format choice (ADR-0067).
/// @note Serialized; never reorder.
enum class TextureUsage : UInt8
{
    BaseColor = 0,   //<! sRGB color, alpha coverage preserved across mips. BC7 / ASTC.
    Normal = 1,      //<! Tangent-space normal, renormalized per mip, Z rebuilt in the shader. BC5 / ASTC.
    Mask = 2,        //<! Linear data such as packed occlusion/roughness/metallic. BC7 or BC4 / ASTC.
    HDR = 3,         //<! Linear high dynamic range (emissive, IBL). BC6H / ASTC HDR.
    UI = 4           //<! Uncompressed RGBA8, no block artifacts.
};

/// @brief Flags of a cooked texture.
enum class TextureLayoutFlags : UInt8
{
    None = 0x00,
    SRGB = 0x01   //<! Sample through an sRGB view (`PixelFormat` itself carries no transfer function).
};

/// @brief Mips smaller than this many bytes are stored together in the `MipTail` chunk (64 KiB).
/// @details The tail is loaded with the texture header, so every texture is immediately usable at low resolution
///          (the renderer clamps `MinLod` to the first resident mip) while the large mips stream in one chunk each.
inline constexpr UInt64 kMipTailMaxBytes = 64ull * 1024ull;

/// @brief Root of a cooked texture: shape, format and mip chain split (24 bytes).
/// @details Followed in the same chunk by `mipCount` `MipEntry`, mip 0 first.
struct TextureLayoutHeader
{
public:
    UInt32 width{ 0u };              //<! Mip 0 width in texels.
    UInt32 height{ 0u };             //<! Mip 0 height in texels.
    UInt32 depthOrArraySize{ 1u };   //<! Depth for `Texture3D`, layer count otherwise (6 for a cube).
    math::PixelFormat format{ math::PixelFormat::Unknown };      //<! Encoded format of every mip.
    TextureDimension dimension{ TextureDimension::Texture2D };   //<! Texture shape.
    TextureUsage usage{ TextureUsage::BaseColor };               //<! Sampling intent.
    TextureLayoutFlags flags{ TextureLayoutFlags::None };        //<! See `TextureLayoutFlags`.
    UInt8 mipCount{ 1u };       //<! Mip levels stored, at most `computeFullMipCount()`.
    UInt8 firstTailMip{ 0u };   //<! First mip stored in `MipTail`; `mipCount` when there is no tail.
    UInt8 reserved[6]{};        //<! Padding to 24 bytes (8-byte aligned `MipEntry` follow); always 0.
};

/// @brief Location of one mip's bytes inside the cooked texture (16 bytes).
/// @details Mips below `firstTailMip` each own a `MipLevel[n]` chunk and start at offset 0 in it; tail mips share the
///          `MipTail` chunk, packed in mip order. Every mip is tightly packed: all layers (or slices) of the mip, block
///          rows without pitch padding. `byteSize` equals `computeMipByteSize()`, which the loader checks.
struct MipEntry
{
public:
    UInt64 byteOffset{ 0u };   //<! Offset of the mip inside its chunk.
    UInt64 byteSize{ 0u };     //<! Size of the mip, all layers included.
};

/// @brief Length of the full mip chain of a texture, down to 1x1(x1).
/// @param[in] dimension Texture shape; only `Texture3D` lets the depth shrink the chain.
/// @param[in] width Mip 0 width in texels.
/// @param[in] height Mip 0 height in texels.
/// @param[in] depthOrArraySize Depth for `Texture3D`, ignored otherwise.
/// @return `floor(log2(largest dimension)) + 1`, or `0` if a dimension is zero.
[[nodiscard]] constexpr UInt32 computeFullMipCount(
    const TextureDimension dimension, const UInt32 width, const UInt32 height, const UInt32 depthOrArraySize
) noexcept
{
    const UInt32 depth = dimension == TextureDimension::Texture3D ? depthOrArraySize : 1u;
    if (width == 0u || height == 0u || depth == 0u)
    {
        return 0u;
    }

    const UInt32 largest = width > height ? (width > depth ? width : depth) : (height > depth ? height : depth);
    return static_cast<UInt32>(std::bit_width(largest));
}

/// @brief Tightly packed byte size of one mip, all layers (or the whole volume slice set) included.
/// @param[in] header Texture shape and format.
/// @param[in] mipIndex Mip level.
/// @return Byte size of the mip, or `0` for an unknown format or a zero dimension.
[[nodiscard]] constexpr UInt64 computeMipByteSize(const TextureLayoutHeader& header, const UInt32 mipIndex) noexcept
{
    const math::PixelFormatInfo& info = math::getPixelFormatInfo(header.format);
    if (header.dimension == TextureDimension::Texture3D)
    {
        return info.get3DTextureMipSizeInBytes(header.width, header.height, header.depthOrArraySize, mipIndex);
    }
    return info.get2DTextureMipSizeInBytes(header.width, header.height, mipIndex) * header.depthOrArraySize;
}

/// @brief Applies the mip-tail rule: the first mip smaller than `kMipTailMaxBytes` starts the tail.
/// @details Mip sizes never grow down the chain, so every mip after it is in the tail as well.
/// @param[in] header Texture shape, format and `mipCount` (its `firstTailMip` is ignored).
/// @return Index of the first tail mip, or `header.mipCount` when every mip is at least `kMipTailMaxBytes`.
[[nodiscard]] constexpr UInt8 computeFirstTailMip(const TextureLayoutHeader& header) noexcept
{
    for (UInt8 mipIndex = 0u; mipIndex < header.mipCount; ++mipIndex)
    {
        if (computeMipByteSize(header, mipIndex) < kMipTailMaxBytes)
        {
            return mipIndex;
        }
    }
    return header.mipCount;
}

static_assert(sizeof(TextureLayoutHeader) == 24, "TextureLayoutHeader must be 24 bytes.");
static_assert(sizeof(MipEntry) == 16, "MipEntry must be 16 bytes.");
static_assert(offsetof(TextureLayoutHeader, format) == 12, "Small fields must follow the three dimensions.");
static_assert(std::is_trivially_copyable_v<TextureLayoutHeader>);
static_assert(std::is_trivially_copyable_v<MipEntry>);

}   // namespace gp::rendercore

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rendercore::TextureLayoutFlags);
