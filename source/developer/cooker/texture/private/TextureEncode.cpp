// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "TextureEncode.hpp"
#include "maths/color/ColorTransfer.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

GP_THIRD_PARTY_INCLUDES_START
#include <astcenc.h>
#include <cmp_core.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cooker
{

namespace
{

/// @brief Quantizes a `[0, 1]` value to `UNorm8`.
/// @param[in] value Value, clamped.
/// @return Rounded byte.
[[nodiscard]] UInt8 toUNorm8(const Float32 value) noexcept
{
    return static_cast<UInt8>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

/// @brief Converts linear texels to 8-bit RGBA, sRGB-encoding RGB when asked.
/// @param[in] texels Linear RGBA texels.
/// @param[in] texelCount Texel count.
/// @param[in] isSRGB True to apply the sRGB OETF to RGB.
/// @param[out] outBytes Receives `texelCount * 4` bytes.
void toRGBA8(
    const Float32* const texels, const USize texelCount, const bool isSRGB, gp::Vector<UInt8>& outBytes
) noexcept
{
    outBytes.resize(texelCount * 4u);
    for (USize i = 0u; i < texelCount * 4u; ++i)
    {
        const bool isColor = isSRGB && (i % 4u) != 3u;
        outBytes[i] =
            toUNorm8(isColor ? math::ColorTransfer::encodeSRGB(std::clamp(texels[i], 0.0f, 1.0f)) : texels[i]);
    }
}

/// @brief Converts linear texels to little-endian RGBA binary16.
/// @param[in] texels Linear RGBA texels.
/// @param[in] texelCount Texel count.
/// @param[in] shouldClampNegative True to clamp below zero (unsigned float formats).
/// @param[out] outHalves Receives `texelCount * 4` halves.
void toRGBA16F(
    const Float32* const texels, const USize texelCount, const bool shouldClampNegative, gp::Vector<UInt16>& outHalves
) noexcept
{
    outHalves.resize(texelCount * 4u);
    for (USize i = 0u; i < texelCount * 4u; ++i)
    {
        outHalves[i] = simd::detail::halfFromFloat(shouldClampNegative ? std::max(texels[i], 0.0f) : texels[i]);
    }
}

/// @brief Encodes every 4x4 block of an RGBA image through a per-block callback.
/// @details A partial edge block repeats the last row and column, so padding texels never bias the endpoints.
/// @param[in] texels `width * height * 4` source values of type `InValue`.
/// @param[in] width Image width.
/// @param[in] height Image height.
/// @param[in] blockBytes Encoded block size.
/// @param[out] outBytes Receives the blocks, row-major.
/// @param[in] encodeBlock `(const InValue* block16x4, UInt8* outBlock) -> bool`.
/// @return False if any block failed.
template <typename InValue, typename InEncode>
[[nodiscard]] bool encodeBlocks(
    const InValue* const texels,
    const UInt32 width,
    const UInt32 height,
    const UInt32 blockBytes,
    gp::Vector<UInt8>& outBytes,
    InEncode encodeBlock
) noexcept
{
    const UInt32 blocksX = (width + 3u) / 4u;
    const UInt32 blocksY = (height + 3u) / 4u;
    outBytes.resize(static_cast<USize>(blocksX) * blocksY * blockBytes);
    InValue block[16u * 4u]{};
    for (UInt32 by = 0u; by < blocksY; ++by)
    {
        for (UInt32 bx = 0u; bx < blocksX; ++bx)
        {
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                const UInt32 x = std::min(bx * 4u + i % 4u, width - 1u);
                const UInt32 y = std::min(by * 4u + i / 4u, height - 1u);
                std::memcpy(&block[i * 4u], &texels[(static_cast<USize>(y) * width + x) * 4u], sizeof(InValue) * 4u);
            }
            if (!encodeBlock(block, &outBytes[(static_cast<USize>(by) * blocksX + bx) * blockBytes]))
            {
                return false;
            }
        }
    }
    return true;
}

/// @brief Encodes a mip with ARM's ASTC encoder.
/// @param[in] texels Linear RGBA texels.
/// @param[in] width Mip width.
/// @param[in] height Mip height.
/// @param[in] format ASTC target format.
/// @param[in] isSRGB True to encode sRGB 8-bit values.
/// @param[out] outBytes Receives 16 bytes per block.
/// @return False if the encoder rejected the configuration or the image.
[[nodiscard]] bool encodeASTC(
    const Float32* const texels,
    const UInt32 width,
    const UInt32 height,
    const math::PixelFormat format,
    const bool isSRGB,
    gp::Vector<UInt8>& outBytes
) noexcept
{
    const math::PixelFormatInfo& info = math::getPixelFormatInfo(format);
    const bool isHDR = info.isHDR;
    const astcenc_profile profile = isHDR ? ASTCENC_PRF_HDR : (isSRGB ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR);

    astcenc_config config{};
    if (astcenc_config_init(profile, info.blockSizeX, info.blockSizeY, 1u, ASTCENC_PRE_MEDIUM, 0u, &config) !=
        ASTCENC_SUCCESS)
    {
        return false;
    }
    // shortcut: one single-threaded context per mip, allocate once per cook and use worker threads when cook time
    // matters.
    astcenc_context* context = nullptr;
    if (astcenc_context_alloc(&config, 1u, &context) != ASTCENC_SUCCESS)
    {
        return false;
    }

    gp::Vector<UInt8> bytes{};
    gp::Vector<Float32> floats{};
    void* slice = nullptr;
    astcenc_image image{ width, height, 1u, isHDR ? ASTCENC_TYPE_F32 : ASTCENC_TYPE_U8, &slice };
    if (isHDR)
    {
        floats.resize(static_cast<USize>(width) * height * 4u);
        std::memcpy(floats.data(), texels, floats.size() * sizeof(Float32));
        slice = floats.data();
    }
    else
    {
        toRGBA8(texels, static_cast<USize>(width) * height, isSRGB, bytes);
        slice = bytes.data();
    }

    const astcenc_swizzle swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
    outBytes.resize(info.get2DTextureMipSizeInBytes(width, height, 0u));
    const astcenc_error error = astcenc_compress_image(context, &image, &swizzle, outBytes.data(), outBytes.size(), 0u);
    astcenc_context_free(context);
    return error == ASTCENC_SUCCESS;
}

}   // namespace

bool encodeTexels(
    const Float32* const texels,
    const UInt32 width,
    const UInt32 height,
    const math::PixelFormat format,
    const bool isSRGB,
    gp::Vector<UInt8>& outBytes
) noexcept
{
    const USize texelCount = static_cast<USize>(width) * static_cast<USize>(height);
    gp::Vector<UInt8> rgba8{};
    gp::Vector<UInt16> rgba16f{};
    switch (format)
    {
    case math::PixelFormat::R8G8B8A8_UNorm:
        toRGBA8(texels, texelCount, isSRGB, outBytes);
        return true;
    case math::PixelFormat::R16G16B16A16_Float:
        toRGBA16F(texels, texelCount, false, rgba16f);
        outBytes.resize(texelCount * 8u);
        std::memcpy(outBytes.data(), rgba16f.data(), outBytes.size());   // Little-endian hosts only, like the runtime.
        return true;
    case math::PixelFormat::BC7_UNorm:
        toRGBA8(texels, texelCount, isSRGB, rgba8);
        return encodeBlocks(
            rgba8.data(),
            width,
            height,
            16u,
            outBytes,
            [](const UInt8* const block, UInt8* const outBlock) -> bool
        {
            return CompressBlockBC7(block, 16u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::BC5_UNorm:
        toRGBA8(texels, texelCount, false, rgba8);
        return encodeBlocks(
            rgba8.data(),
            width,
            height,
            16u,
            outBytes,
            [](const UInt8* const block, UInt8* const outBlock) -> bool
        {
            UInt8 red[16]{};
            UInt8 green[16]{};
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                red[i] = block[i * 4u];
                green[i] = block[i * 4u + 1u];
            }
            return CompressBlockBC5(red, 4u, green, 4u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::BC4_UNorm:
        toRGBA8(texels, texelCount, false, rgba8);
        return encodeBlocks(
            rgba8.data(),
            width,
            height,
            8u,
            outBytes,
            [](const UInt8* const block, UInt8* const outBlock) -> bool
        {
            UInt8 red[16]{};
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                red[i] = block[i * 4u];
            }
            return CompressBlockBC4(red, 4u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::BC6H_UFloat:
        toRGBA16F(texels, texelCount, true, rgba16f);
        return encodeBlocks(
            rgba16f.data(),
            width,
            height,
            16u,
            outBytes,
            [](const UInt16* const block, UInt8* const outBlock) -> bool
        {
            UInt16 rgb[16u * 3u]{};
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                std::memcpy(&rgb[i * 3u], &block[i * 4u], sizeof(UInt16) * 3u);
            }
            return CompressBlockBC6(rgb, 12u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::ASTC_4x4_UNorm:
    case math::PixelFormat::ASTC_6x6_UNorm:
    case math::PixelFormat::ASTC_8x8_UNorm:
    case math::PixelFormat::ASTC_10x10_UNorm:
    case math::PixelFormat::ASTC_12x12_UNorm:
    case math::PixelFormat::ASTC_4x4_Float:
        return encodeASTC(texels, width, height, format, isSRGB, outBytes);
    default:
        break;
    }
    return false;
}

}   // namespace gp::cooker
