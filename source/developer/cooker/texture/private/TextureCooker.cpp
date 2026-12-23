// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "TextureCooker.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/color/ColorTransfer.hpp"
#include "memory/Memory.hpp"
#include "TextureEncode.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::cooker
{

namespace
{

/// @brief One mip level as linear `Float32` RGBA.
struct LinearMip
{
public:
    UInt32 width{ 0u };
    UInt32 height{ 0u };
    gp::Vector<Float32> texels{};   //<! `width * height * 4` values.
};

/// @brief Step 1: converts the image to linear `Float32` RGBA.
/// @param[in] image Valid source image.
/// @param[out] outMip Receives mip 0.
void toLinear(const ImageDescription& image, LinearMip& outMip) noexcept
{
    const USize valueCount = static_cast<USize>(image.width) * image.height * 4u;
    outMip.width = image.width;
    outMip.height = image.height;
    outMip.texels.resize(valueCount);
    if (image.pixelType == ImagePixelType::Float32)
    {
        gp::memory::copyMemory(outMip.texels.data(), image.pixels.data(), valueCount * sizeof(Float32));
    }
    else
    {
        // 8-bit images have 256 possible values: decode those once instead of calling `pow` per channel.
        Float32 linear[256]{};
        Float32 color[256]{};
        for (UInt32 value = 0u; value < 256u; ++value)
        {
            linear[value] = static_cast<Float32>(value) / 255.0f;
            color[value] = (image.colorSpace == ImageColorSpace::SRGB) ? math::ColorTransfer::decodeSRGB(linear[value])
                                                                       : linear[value];
        }
        for (USize i = 0u; i < valueCount; ++i)
        {
            outMip.texels[i] = ((i % 4u) != 3u ? color : linear)[image.pixels[i]];
        }
        return;
    }

    if (image.colorSpace == ImageColorSpace::SRGB)
    {
        for (USize i = 0u; i < valueCount; ++i)
        {
            if (i % 4u != 3u)
            {
                outMip.texels[i] = math::ColorTransfer::decodeSRGB(outMip.texels[i]);
            }
        }
    }
}

/// @brief 2x2 box filter to the next mip; odd edges reuse their last row or column.
/// @param[in] source Mip to reduce.
/// @param[out] outMip Receives the half-size mip.
void downsample(const LinearMip& source, LinearMip& outMip) noexcept
{
    outMip.width = gp::math::max(1u, source.width / 2u);
    outMip.height = gp::math::max(1u, source.height / 2u);
    outMip.texels.resize(static_cast<USize>(outMip.width) * outMip.height * 4u);
    for (UInt32 y = 0u; y < outMip.height; ++y)
    {
        const UInt32 y0 = gp::math::min(y * 2u, source.height - 1u);
        const UInt32 y1 = gp::math::min(y * 2u + 1u, source.height - 1u);
        for (UInt32 x = 0u; x < outMip.width; ++x)
        {
            const UInt32 x0 = gp::math::min(x * 2u, source.width - 1u);
            const UInt32 x1 = gp::math::min(x * 2u + 1u, source.width - 1u);
            const Float32* const a = &source.texels[(static_cast<USize>(y0) * source.width + x0) * 4u];
            const Float32* const b = &source.texels[(static_cast<USize>(y0) * source.width + x1) * 4u];
            const Float32* const c = &source.texels[(static_cast<USize>(y1) * source.width + x0) * 4u];
            const Float32* const d = &source.texels[(static_cast<USize>(y1) * source.width + x1) * 4u];
            Float32* const out = &outMip.texels[(static_cast<USize>(y) * outMip.width + x) * 4u];
            for (UInt32 channel = 0u; channel < 4u; ++channel)
            {
                out[channel] = (a[channel] + b[channel] + c[channel] + d[channel]) * 0.25f;
            }
        }
    }
}

/// @brief Renormalizes the `[0, 1]`-encoded tangent-space normals of a mip (averaging shortens them).
/// @param[in,out] mip Mip to fix.
void renormalizeNormals(LinearMip& mip) noexcept
{
    for (USize i = 0u; i < mip.texels.size(); i += 4u)
    {
        Float32 x = mip.texels[i] * 2.0f - 1.0f;
        Float32 y = mip.texels[i + 1u] * 2.0f - 1.0f;
        Float32 z = mip.texels[i + 2u] * 2.0f - 1.0f;
        const Float32 length = gp::math::sqrt(x * x + y * y + z * z);
        if (length > 1e-6f)
        {
            x /= length;
            y /= length;
            z /= length;
        }
        else
        {
            x = 0.0f;
            y = 0.0f;
            z = 1.0f;
        }
        mip.texels[i] = x * 0.5f + 0.5f;
        mip.texels[i + 1u] = y * 0.5f + 0.5f;
        mip.texels[i + 2u] = z * 0.5f + 0.5f;
    }
}

/// @brief Fraction of texels whose scaled alpha passes the alpha test.
/// @param[in] mip Mip to measure.
/// @param[in] cutoff Alpha-test threshold.
/// @param[in] scale Alpha multiplier.
/// @return Coverage in `[0, 1]`.
[[nodiscard]] Float32 computeAlphaCoverage(const LinearMip& mip, const Float32 cutoff, const Float32 scale) noexcept
{
    USize passing = 0u;
    for (USize i = 3u; i < mip.texels.size(); i += 4u)
    {
        passing += gp::math::min(1.0f, mip.texels[i] * scale) > cutoff ? 1u : 0u;
    }
    return static_cast<Float32>(passing) / (static_cast<Float32>(mip.texels.size()) * 0.25f);
}

/// @brief Rescales a mip's alpha so its alpha-test coverage matches mip 0's (binary search on the scale).
/// @param[in,out] mip Mip to fix.
/// @param[in] cutoff Alpha-test threshold.
/// @param[in] targetCoverage Coverage of mip 0.
void preserveAlphaCoverage(LinearMip& mip, const Float32 cutoff, const Float32 targetCoverage) noexcept
{
    Float32 low = 0.0f;
    Float32 high = 1.0f / gp::math::max(cutoff, 1e-3f) * 4.0f;
    Float32 bestScale = 1.0f;
    Float32 bestError = gp::math::abs(computeAlphaCoverage(mip, cutoff, 1.0f) - targetCoverage);
    for (UInt32 iteration = 0u; iteration < 24u; ++iteration)
    {
        const Float32 scale = (low + high) * 0.5f;
        const Float32 coverage = computeAlphaCoverage(mip, cutoff, scale);
        const Float32 error = gp::math::abs(coverage - targetCoverage);
        if (error < bestError)
        {
            bestError = error;
            bestScale = scale;
        }
        if (coverage < targetCoverage)
        {
            low = scale;
        }
        else
        {
            high = scale;
        }
    }

    for (USize i = 3u; i < mip.texels.size(); i += 4u)
    {
        mip.texels[i] = gp::math::min(1.0f, mip.texels[i] * bestScale);
    }
}

}   // namespace

math::PixelFormat selectTextureFormat(const TextureCookSettings& settings, const CookPlatform platform) noexcept
{
    using rendercore::TextureUsage;
    if (settings.usage == TextureUsage::UI)
    {
        return math::PixelFormat::R8G8B8A8_UNorm;
    }

    switch (platform)
    {
    case CookPlatform::DesktopBC:
        switch (settings.usage)
        {
        case TextureUsage::Normal:
            return math::PixelFormat::BC5_UNorm;
        case TextureUsage::Mask:
            return settings.isSingleChannel ? math::PixelFormat::BC4_UNorm : math::PixelFormat::BC7_UNorm;
        case TextureUsage::HDR:
            return math::PixelFormat::BC6H_UFloat;
        default:
            return math::PixelFormat::BC7_UNorm;
        }
    case CookPlatform::MobileASTC:
        switch (settings.usage)
        {
        case TextureUsage::Mask:
            return math::PixelFormat::ASTC_6x6_UNorm;
        case TextureUsage::HDR:
            return math::PixelFormat::ASTC_4x4_Float;
        default:
            return math::PixelFormat::ASTC_4x4_UNorm;
        }
    default:
        break;
    }
    return settings.usage == TextureUsage::HDR ? math::PixelFormat::R16G16B16A16_Float
                                               : math::PixelFormat::R8G8B8A8_UNorm;
}

bool cookTexture(
    const ImageDescription& image,
    const TextureCookSettings& settings,
    const CookPlatform platform,
    AssetBlobWriter& writer,
    gp::thread::JobSystem* const jobSystem
) noexcept
{
    using rendercore::TextureUsage;
    if (!image.isValid())
    {
        return false;
    }

    // 1-2. Linear mip chain.
    const UInt32 fullMipCount =
        rendercore::computeFullMipCount(rendercore::TextureDimension::Texture2D, image.width, image.height, 1u);
    const UInt32 mipCount = settings.shouldGenerateMips ? gp::math::min(fullMipCount, 255u) : 1u;
    gp::Vector<LinearMip> mips{};
    mips.resize(mipCount);
    toLinear(image, mips[0]);

    const bool shouldPreserveCoverage =
        settings.usage == TextureUsage::BaseColor && settings.alphaCoverageCutoff > 0.0f;
    const Float32 targetCoverage =
        shouldPreserveCoverage ? computeAlphaCoverage(mips[0], settings.alphaCoverageCutoff, 1.0f) : 0.0f;
    for (UInt32 mip = 1u; mip < mipCount; ++mip)
    {
        downsample(mips[mip - 1u], mips[mip]);
        if (settings.usage == TextureUsage::Normal)
        {
            renormalizeNormals(mips[mip]);
        }
        if (shouldPreserveCoverage)
        {
            preserveAlphaCoverage(mips[mip], settings.alphaCoverageCutoff, targetCoverage);
        }
    }

    // 3-4. Encode and lay out.
    rendercore::TextureLayoutHeader header{};
    header.width = image.width;
    header.height = image.height;
    header.depthOrArraySize = 1u;
    header.format = selectTextureFormat(settings, platform);
    header.dimension = rendercore::TextureDimension::Texture2D;
    header.usage = settings.usage;
    const bool isSRGB = image.colorSpace == ImageColorSpace::SRGB &&
                        (settings.usage == TextureUsage::BaseColor || settings.usage == TextureUsage::UI);
    header.flags = isSRGB ? rendercore::TextureLayoutFlags::SRGB : rendercore::TextureLayoutFlags::None;
    header.mipCount = static_cast<UInt8>(mipCount);
    header.firstTailMip = rendercore::computeFirstTailMip(header);

    gp::Vector<rendercore::MipEntry> entries{};
    gp::Vector<UInt8> tail{};
    gp::Vector<UInt8> encoded{};
    entries.resize(mipCount);
    for (UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        if (!encodeTexels(
                mips[mip].texels.data(),
                mips[mip].width,
                mips[mip].height,
                header.format,
                isSRGB,
                encoded,
                settings.compressionQuality,
                jobSystem
            ) ||
            encoded.size() != rendercore::computeMipByteSize(header, mip))
        {
            return false;
        }

        entries[mip].byteSize = encoded.size();
        if (mip < header.firstTailMip)
        {
            writer.addChunk(asset::makeMipLevelChunk(mip), encoded);
            continue;
        }
        // Tail mips start on 16 bytes, one block, so each can be uploaded straight from the chunk.
        tail.resize((tail.size() + 15u) & ~static_cast<USize>(15u), 0u);
        entries[mip].byteOffset = tail.size();
        tail.append(encoded.data(), encoded.size());
    }
    if (!tail.isEmpty())
    {
        writer.addChunk(asset::ChunkType::MipTail, tail);
    }

    gp::Vector<UInt8> layout{};
    layout.append(reinterpret_cast<const UInt8*>(&header), sizeof(header));
    layout.append(reinterpret_cast<const UInt8*>(entries.data()), entries.size() * sizeof(rendercore::MipEntry));
    writer.addChunk(asset::ChunkType::TextureLayout, layout);
    return true;
}

}   // namespace gp::cooker
