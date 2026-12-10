// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "TextureCooker.hpp"
#include "format/AssetBlobValidation.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/color/ColorTransfer.hpp"
#include "memory/Memory.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

/// @brief Decoded view of a cooked `GPTX` blob.
struct CookedTexture
{
    gp::Vector<UInt8> blob{};
    rendercore::TextureLayoutHeader header{};
    gp::Vector<rendercore::MipEntry> entries{};
    gp::Vector<gp::ConstVectorView<UInt8>> mips{};
};

/// @brief Makes an RGBA8 image filled by a callback `(x, y, texel)`.
template <typename InFill>
ImageDescription makeImage(const UInt32 width, const UInt32 height, const ImageColorSpace colorSpace, InFill fill)
{
    ImageDescription image{};
    image.width = width;
    image.height = height;
    image.colorSpace = colorSpace;
    image.pixels.resize(static_cast<USize>(width) * height * 4u);
    for (UInt32 y = 0u; y < height; ++y)
    {
        for (UInt32 x = 0u; x < width; ++x)
        {
            fill(x, y, &image.pixels[(static_cast<USize>(y) * width + x) * 4u]);
        }
    }
    return image;
}

/// @brief Cooks, validates the blob, and resolves every mip's bytes through its layout entry.
void cookAndRead(
    const ImageDescription& image, const TextureCookSettings& settings, const CookPlatform platform, CookedTexture& out
)
{
    AssetBlobWriter writer(asset::AssetType::Texture, 1u, 0u, kTextureCookerVersion);
    ASSERT_TRUE(cookTexture(image, settings, platform, writer));
    out.blob = writer.finish();

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(out.blob, asset::AssetType::Texture, view), asset::AssetBlobError::None);
    const gp::ConstVectorView<UInt8> layout = view.getRawChunkBytes(asset::ChunkType::TextureLayout);
    ASSERT_GE(layout.size(), sizeof(out.header));
    gp::memory::copyMemory(&out.header, layout.data(), sizeof(out.header));
    ASSERT_EQ(layout.size(), sizeof(out.header) + out.header.mipCount * sizeof(rendercore::MipEntry));
    out.entries.resize(out.header.mipCount);
    gp::memory::copyMemory(
        out.entries.data(), layout.data() + sizeof(out.header), out.entries.size() * sizeof(rendercore::MipEntry)
    );
    EXPECT_EQ(out.header.firstTailMip, rendercore::computeFirstTailMip(out.header));

    const gp::ConstVectorView<UInt8> tail = view.getRawChunkBytes(asset::ChunkType::MipTail);
    for (UInt32 mip = 0u; mip < out.header.mipCount; ++mip)
    {
        const rendercore::MipEntry& entry = out.entries[mip];
        ASSERT_EQ(entry.byteSize, rendercore::computeMipByteSize(out.header, mip));
        if (mip < out.header.firstTailMip)
        {
            const gp::ConstVectorView<UInt8> chunk = view.getRawChunkBytes(asset::makeMipLevelChunk(mip));
            ASSERT_EQ(chunk.size(), entry.byteSize);
            EXPECT_EQ(entry.byteOffset, 0u);
            out.mips.pushBack(chunk);
        }
        else
        {
            ASSERT_LE(entry.byteOffset + entry.byteSize, tail.size());
            EXPECT_EQ(entry.byteOffset % 16u, 0u);
            out.mips.pushBack(tail.slice(static_cast<USize>(entry.byteOffset), static_cast<USize>(entry.byteSize)));
        }
    }
}

}   // namespace

TEST(TextureCookerTest, MipChainHalvesOddDimensionsDownToOneTexel)
{
    const ImageDescription image = makeImage(
        37u,
        20u,
        ImageColorSpace::Linear,
        [](const UInt32, const UInt32, UInt8* const texel) -> void
    {
        gp::memory::setMemory(texel, 100, 4u);
    }
    );
    TextureCookSettings settings{};
    settings.usage = rendercore::TextureUsage::Mask;

    CookedTexture cooked{};
    cookAndRead(image, settings, CookPlatform::Uncompressed, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    const UInt32 expected[6][2]{
        { 37, 20 },
        { 18, 10 },
        {  9,  5 },
        {  4,  2 },
        {  2,  1 },
        {  1,  1 }
    };
    ASSERT_EQ(cooked.header.mipCount, 6u);
    EXPECT_EQ(cooked.header.format, math::PixelFormat::R8G8B8A8_UNorm);
    EXPECT_EQ(cooked.header.flags, rendercore::TextureLayoutFlags::None);
    for (UInt32 mip = 0u; mip < 6u; ++mip)
    {
        EXPECT_EQ(cooked.entries[mip].byteSize, expected[mip][0] * expected[mip][1] * 4u);
        EXPECT_EQ(cooked.mips[mip][0], 100u);   // A flat image stays flat.
    }

    settings.shouldGenerateMips = false;
    CookedTexture single{};
    cookAndRead(image, settings, CookPlatform::Uncompressed, single);
    EXPECT_EQ(single.header.mipCount, 1u);
}

TEST(TextureCookerTest, LargeMipsGetOwnChunksAndSmallOnesTheTail)
{
    const ImageDescription image = makeImage(
        256u,
        256u,
        ImageColorSpace::SRGB,
        [](const UInt32 x, const UInt32 y, UInt8* const texel) -> void
    {
        texel[0] = static_cast<UInt8>(x);
        texel[1] = static_cast<UInt8>(y);
        texel[2] = 0u;
        texel[3] = 255u;
    }
    );
    CookedTexture cooked{};
    cookAndRead(image, TextureCookSettings{}, CookPlatform::Uncompressed, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    // 256x256 RGBA8 = 256 KiB, 128x128 = 64 KiB (not below the tail limit), 64x64 = 16 KiB goes to the tail.
    EXPECT_EQ(cooked.header.firstTailMip, 2u);
    EXPECT_EQ(cooked.header.flags, rendercore::TextureLayoutFlags::SRGB);
    EXPECT_EQ(cooked.mips[0][4u * 200u], 200u);   // Mip 0 stored as authored (sRGB in, sRGB out).
}

TEST(TextureCookerTest, BaseColorIsAveragedInLinearSpace)
{
    // Black/white checker: a gamma-space average would give 128, the linear one encodes back to ~188.
    const ImageDescription image = makeImage(
        2u,
        2u,
        ImageColorSpace::SRGB,
        [](const UInt32 x, const UInt32 y, UInt8* const texel) -> void
    {
        const UInt8 value = (x + y) % 2u == 0u ? 0u : 255u;
        texel[0] = value;
        texel[1] = value;
        texel[2] = value;
        texel[3] = 255u;
    }
    );
    CookedTexture cooked{};
    cookAndRead(image, TextureCookSettings{}, CookPlatform::Uncompressed, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    ASSERT_EQ(cooked.header.mipCount, 2u);
    const Int32 expected = static_cast<Int32>(std::lround(math::ColorTransfer::encodeSRGB(0.5f) * 255.0f));
    EXPECT_NEAR(cooked.mips[1][0], expected, 1);
    EXPECT_NEAR(cooked.mips[1][2], expected, 1);
    EXPECT_EQ(cooked.mips[1][3], 255u);
}

TEST(TextureCookerTest, NormalMipsAreRenormalized)
{
    // Normals tilted +-37 degrees around Y: their plain average (0, 0, 0.8) is too short.
    const ImageDescription image = makeImage(
        2u,
        2u,
        ImageColorSpace::Linear,
        [](const UInt32 x, const UInt32, UInt8* const texel) -> void
    {
        const Float32 nx = x == 0u ? -0.6f : 0.6f;
        texel[0] = static_cast<UInt8>(std::lround((nx * 0.5f + 0.5f) * 255.0f));
        texel[1] = 128u;
        texel[2] = static_cast<UInt8>(std::lround((0.8f * 0.5f + 0.5f) * 255.0f));
        texel[3] = 255u;
    }
    );
    TextureCookSettings settings{};
    settings.usage = rendercore::TextureUsage::Normal;
    CookedTexture cooked{};
    cookAndRead(image, settings, CookPlatform::Uncompressed, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    const auto decode = [](const UInt8 value) -> Float32
    {
        return static_cast<Float32>(value) / 255.0f * 2.0f - 1.0f;
    };
    const Float32 x = decode(cooked.mips[1][0]);
    const Float32 y = decode(cooked.mips[1][1]);
    const Float32 z = decode(cooked.mips[1][2]);
    EXPECT_NEAR(gp::math::sqrt(x * x + y * y + z * z), 1.0f, 0.02f);
    EXPECT_GT(z, 0.98f);
}

TEST(TextureCookerTest, AlphaCoverageIsPreservedAcrossMips)
{
    // Hash noise in alpha: 2x2 averaging pulls every value toward 0.5, so coverage at 0.8 collapses without help.
    const auto noise = [](const UInt32 x, const UInt32 y, UInt8* const texel) -> void
    {
        UInt32 hash = x * 73856093u ^ y * 19349663u;
        hash = (hash ^ (hash >> 13u)) * 0x5bd1e995u;
        texel[0] = 255u;
        texel[1] = 255u;
        texel[2] = 255u;
        texel[3] = static_cast<UInt8>(hash >> 24u);
    };
    const ImageDescription image = makeImage(64u, 64u, ImageColorSpace::SRGB, noise);
    const auto coverage = [](const gp::ConstVectorView<UInt8> mip) -> Float32
    {
        UInt32 passing = 0u;
        for (USize i = 3u; i < mip.size(); i += 4u)
        {
            passing += mip[i] > 204u ? 1u : 0u;   // 0.8 * 255
        }
        return static_cast<Float32>(passing) / (static_cast<Float32>(mip.size()) * 0.25f);
    };

    TextureCookSettings settings{};
    settings.alphaCoverageCutoff = 0.8f;
    CookedTexture preserved{};
    cookAndRead(image, settings, CookPlatform::Uncompressed, preserved);
    settings.alphaCoverageCutoff = 0.0f;
    CookedTexture plain{};
    cookAndRead(image, settings, CookPlatform::Uncompressed, plain);
    if (HasFatalFailure())
    {
        return;
    }

    const Float32 target = coverage(preserved.mips[0]);
    ASSERT_GT(target, 0.1f);
    for (UInt32 mip = 1u; mip <= 3u; ++mip)   // Down to 8x8: enough texels for a 5% tolerance.
    {
        EXPECT_NEAR(coverage(preserved.mips[mip]), target, 0.05f) << "mip " << mip;
    }
    EXPECT_LT(coverage(plain.mips[3]), target - 0.1f);   // Proves the test would catch a regression.
}

TEST(TextureCookerTest, HdrIsStoredAsHalfFloat)
{
    ImageDescription image{};
    image.width = 4u;
    image.height = 4u;
    image.pixelType = ImagePixelType::Float32;
    image.colorSpace = ImageColorSpace::Linear;
    image.pixels.resize(4u * 4u * 16u);
    const Float32 value = 8.0f;   // Above 1: must not be clamped.
    for (USize i = 0u; i < image.pixels.size(); i += 4u)
    {
        gp::memory::copyMemory(&image.pixels[i], &value, sizeof(value));
    }
    TextureCookSettings settings{};
    settings.usage = rendercore::TextureUsage::HDR;
    CookedTexture cooked{};
    cookAndRead(image, settings, CookPlatform::Uncompressed, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    EXPECT_EQ(cooked.header.format, math::PixelFormat::R16G16B16A16_Float);
    UInt16 half = 0u;
    gp::memory::copyMemory(&half, cooked.mips[2].data(), sizeof(half));
    EXPECT_EQ(half, 0x4800u);   // 8.0 in binary16.
}

TEST(TextureCookerTest, DecodesTgaAndRejectsGarbage)
{
    // 2x1 uncompressed 32-bit TGA, bottom-up, BGRA.
    const UInt8 tga[18 + 8]{ 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 32, 8, 10, 20, 30, 255, 40, 50, 60, 128 };
    ImageDescription image{};
    ASSERT_TRUE(decodeImage(gp::ConstVectorView<UInt8>(tga), ImageColorSpace::SRGB, image));
    EXPECT_EQ(image.width, 2u);
    EXPECT_EQ(image.height, 1u);
    EXPECT_EQ(image.pixelType, ImagePixelType::UInt8);
    EXPECT_EQ(image.colorSpace, ImageColorSpace::SRGB);
    EXPECT_EQ(image.pixels[0], 30u);   // R from BGRA.
    EXPECT_EQ(image.pixels[7], 128u);

    const UInt8 garbage[8]{ 1, 2, 3, 4, 5, 6, 7, 8 };
    EXPECT_FALSE(decodeImage(gp::ConstVectorView<UInt8>(garbage), ImageColorSpace::SRGB, image));
    EXPECT_FALSE(image.isValid());
}

TEST(TextureCookerTest, OrmPackingTakesOcclusionFromItsOwnMap)
{
    const ImageDescription occlusion = makeImage(
        2u,
        2u,
        ImageColorSpace::Linear,
        [](const UInt32, const UInt32, UInt8* const texel) -> void
    {
        gp::memory::setMemory(texel, 50, 4u);
    }
    );
    const ImageDescription roughnessMetallic = makeImage(
        2u,
        2u,
        ImageColorSpace::Linear,
        [](const UInt32, const UInt32, UInt8* const texel) -> void
    {
        texel[0] = 0u;
        texel[1] = 120u;
        texel[2] = 240u;
        texel[3] = 7u;
    }
    );
    ImageDescription orm{};
    ASSERT_TRUE(packOcclusionRoughnessMetallic(occlusion, roughnessMetallic, orm));
    EXPECT_EQ(orm.pixels[0], 50u);
    EXPECT_EQ(orm.pixels[1], 120u);
    EXPECT_EQ(orm.pixels[2], 240u);
    EXPECT_EQ(orm.pixels[3], 255u);

    const ImageDescription smaller = makeImage(
        1u,
        1u,
        ImageColorSpace::Linear,
        [](const UInt32, const UInt32, UInt8* const) -> void
    {
    }
    );
    EXPECT_FALSE(packOcclusionRoughnessMetallic(smaller, roughnessMetallic, orm));
}

}   // namespace gp::cooker::tests
