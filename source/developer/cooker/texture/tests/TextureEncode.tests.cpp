// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "TextureEncode.hpp"
#include "maths/color/PixelFormat.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "memory/Memory.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/jobs/JobSystemDesc.hpp"
#include <cmath>
#include <gtest/gtest.h>

GP_THIRD_PARTY_INCLUDES_START
#include <astcenc.h>
#include <cmp_core.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cooker::tests
{

namespace
{

// Odd sizes on purpose: neither 4 nor 6 divides them, so every edge-block path runs.
constexpr UInt32 kWidth = 37u;
constexpr UInt32 kHeight = 22u;

/// @brief Smooth linear RGBA test image, values in `[0, 1]`.
gp::Vector<Float32> makeTestImage()
{
    gp::Vector<Float32> texels{};
    texels.resize(static_cast<USize>(kWidth) * kHeight * 4u);
    for (UInt32 y = 0u; y < kHeight; ++y)
    {
        for (UInt32 x = 0u; x < kWidth; ++x)
        {
            const Float32 u = static_cast<Float32>(x) / static_cast<Float32>(kWidth - 1u);
            const Float32 v = static_cast<Float32>(y) / static_cast<Float32>(kHeight - 1u);
            Float32* const texel = &texels[(static_cast<USize>(y) * kWidth + x) * 4u];
            // Two-color blend along a wavy ramp: RGB stay correlated like real albedo, alpha varies on its own.
            const Float32 t = 0.5f + 0.45f * std::sin(u * 9.0f + v * 5.0f);
            texel[0] = 0.05f + 0.9f * t;
            texel[1] = 0.2f + 0.6f * t;
            texel[2] = 0.8f - 0.6f * t;
            texel[3] = 1.0f - 0.5f * u;
        }
    }
    return texels;
}

/// @brief PSNR in dB between two 8-bit channels sampled from RGBA8 buffers.
/// @param[in] reference Reference RGBA8 image.
/// @param[in] decoded Decoded RGBA8 image, same size.
/// @param[in] channelCount Channels compared, starting at R.
/// @return PSNR, or 99 for a perfect match.
Float64 computePSNR(const gp::Vector<UInt8>& reference, const gp::Vector<UInt8>& decoded, const UInt32 channelCount)
{
    Float64 squaredError = 0.0;
    USize sampleCount = 0u;
    for (USize i = 0u; i < reference.size(); ++i)
    {
        if (i % 4u < channelCount)
        {
            const Float64 delta = static_cast<Float64>(reference[i]) - static_cast<Float64>(decoded[i]);
            squaredError += delta * delta;
            ++sampleCount;
        }
    }
    const Float64 mse = squaredError / static_cast<Float64>(sampleCount);
    return mse == 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

/// @brief The 8-bit reference the encoders see.
gp::Vector<UInt8> toBytes(const gp::Vector<Float32>& texels)
{
    gp::Vector<UInt8> bytes{};
    bytes.resize(texels.size());
    for (USize i = 0u; i < texels.size(); ++i)
    {
        bytes[i] = static_cast<UInt8>(std::lround(texels[i] * 255.0f));
    }
    return bytes;
}

/// @brief Decodes 4x4 blocks back to RGBA8 through a per-block callback `(block, outRgba16x4)`.
template <typename InDecode>
gp::Vector<UInt8> decodeBlocks(const gp::Vector<UInt8>& encoded, const UInt32 blockBytes, InDecode decodeBlock)
{
    const UInt32 blocksX = (kWidth + 3u) / 4u;
    gp::Vector<UInt8> image{};
    image.resize(static_cast<USize>(kWidth) * kHeight * 4u);
    for (USize blockIndex = 0u; blockIndex * blockBytes < encoded.size(); ++blockIndex)
    {
        UInt8 rgba[64]{};
        decodeBlock(&encoded[blockIndex * blockBytes], rgba);
        const UInt32 bx = static_cast<UInt32>(blockIndex % blocksX);
        const UInt32 by = static_cast<UInt32>(blockIndex / blocksX);
        for (UInt32 i = 0u; i < 16u; ++i)
        {
            const UInt32 x = bx * 4u + i % 4u;
            const UInt32 y = by * 4u + i / 4u;
            if (x < kWidth && y < kHeight)
            {
                gp::memory::copyMemory(&image[(static_cast<USize>(y) * kWidth + x) * 4u], &rgba[i * 4u], 4u);
            }
        }
    }
    return image;
}

/// @brief Encodes the test image and checks the byte count against the format's block math.
void encodeAndCheckSize(const math::PixelFormat format, const gp::Vector<Float32>& texels, gp::Vector<UInt8>& outBytes)
{
    ASSERT_TRUE(encodeTexels(texels.data(), kWidth, kHeight, format, false, outBytes));
    const math::PixelFormatInfo& info = math::getPixelFormatInfo(format);
    EXPECT_EQ(
        outBytes.size(), info.getBlockCountForWidth(kWidth) * info.getBlockCountForHeight(kHeight) * info.blockBytes
    );
}

}   // namespace

// The BC7 library fills a global table on first use and marks it ready too early: worker threads that started together
// encoded garbage. Only the first BC7 encode of a process can show it, so this test must stay the first BC7 test.
TEST(TextureEncodeTest, BC7FirstUseFromManyThreadsMatchesSerialOutput)
{
    constexpr UInt32 kSize = 256u;
    gp::Vector<Float32> texels{};
    for (UInt32 i = 0u; i < kSize * kSize; ++i)
    {
        const Float32 green = 0.35f + 0.3f * static_cast<Float32>(i % kSize + i / kSize) / (2.0f * kSize);
        const Float32 texel[4]{ 0.75f, green, 0.25f, 1.0f };
        texels.append(texel, 4u);
    }

    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 8u;
    gp::thread::JobSystem jobSystem{};
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
    gp::Vector<UInt8> parallel{};
    gp::Vector<UInt8> serial{};
    constexpr math::PixelFormat kFormat = math::PixelFormat::BC7_UNorm;
    ASSERT_TRUE(encodeTexels(texels.data(), kSize, kSize, kFormat, false, parallel, 0.1f, &jobSystem));
    ASSERT_TRUE(encodeTexels(texels.data(), kSize, kSize, kFormat, false, serial, 0.1f, nullptr));
    ASSERT_EQ(parallel.size(), serial.size());
    EXPECT_EQ(gp::memory::compareMemory(parallel.data(), serial.data(), serial.size()), 0);
    jobSystem.shutdown();
}

TEST(TextureEncodeTest, BC7MeetsQualityBar)
{
    const gp::Vector<Float32> texels = makeTestImage();
    gp::Vector<UInt8> encoded{};
    encodeAndCheckSize(math::PixelFormat::BC7_UNorm, texels, encoded);
    ASSERT_EQ(encoded.size(), 10u * 6u * 16u);

    const gp::Vector<UInt8> decoded = decodeBlocks(
        encoded,
        16u,
        [](const UInt8* const block, UInt8* const outRgba) -> void
    {
        UInt8 cmp[16]{};
        gp::memory::copyMemory(cmp, block, 16u);
        DecompressBlockBC7(cmp, outRgba, nullptr);
    }
    );
    EXPECT_GT(computePSNR(toBytes(texels), decoded, 4u), 38.0);
}

TEST(TextureEncodeTest, BC5AndBC4MeetQualityBar)
{
    const gp::Vector<Float32> texels = makeTestImage();
    gp::Vector<UInt8> bc5{};
    encodeAndCheckSize(math::PixelFormat::BC5_UNorm, texels, bc5);
    const gp::Vector<UInt8> decoded5 = decodeBlocks(
        bc5,
        16u,
        [](const UInt8* const block, UInt8* const outRgba) -> void
    {
        UInt8 cmp[16]{};
        UInt8 red[16]{};
        UInt8 green[16]{};
        gp::memory::copyMemory(cmp, block, 16u);
        DecompressBlockBC5(cmp, red, green, nullptr);
        for (UInt32 i = 0u; i < 16u; ++i)
        {
            outRgba[i * 4u] = red[i];
            outRgba[i * 4u + 1u] = green[i];
        }
    }
    );
    EXPECT_GT(computePSNR(toBytes(texels), decoded5, 2u), 40.0);

    gp::Vector<UInt8> bc4{};
    encodeAndCheckSize(math::PixelFormat::BC4_UNorm, texels, bc4);
    ASSERT_EQ(bc4.size(), 10u * 6u * 8u);
    const gp::Vector<UInt8> decoded4 = decodeBlocks(
        bc4,
        8u,
        [](const UInt8* const block, UInt8* const outRgba) -> void
    {
        UInt8 cmp[8]{};
        UInt8 red[16]{};
        gp::memory::copyMemory(cmp, block, 8u);
        DecompressBlockBC4(cmp, red, nullptr);
        for (UInt32 i = 0u; i < 16u; ++i)
        {
            outRgba[i * 4u] = red[i];
        }
    }
    );
    EXPECT_GT(computePSNR(toBytes(texels), decoded4, 1u), 40.0);
}

TEST(TextureEncodeTest, BC6HKeepsHdrRange)
{
    gp::Vector<Float32> texels = makeTestImage();
    for (Float32& value: texels)
    {
        value *= 16.0f;   // Well past 1: an LDR path would clamp.
    }
    gp::Vector<UInt8> encoded{};
    encodeAndCheckSize(math::PixelFormat::BC6H_UFloat, texels, encoded);

    Float64 squaredError = 0.0;
    USize sampleCount = 0u;
    const UInt32 blocksX = (kWidth + 3u) / 4u;
    for (USize blockIndex = 0u; blockIndex * 16u < encoded.size(); ++blockIndex)
    {
        UInt8 cmp[16]{};
        UInt16 rgb[48]{};
        gp::memory::copyMemory(cmp, &encoded[blockIndex * 16u], 16u);
        DecompressBlockBC6(cmp, rgb, nullptr);
        for (UInt32 i = 0u; i < 16u; ++i)
        {
            const UInt32 x = static_cast<UInt32>(blockIndex % blocksX) * 4u + i % 4u;
            const UInt32 y = static_cast<UInt32>(blockIndex / blocksX) * 4u + i / 4u;
            if (x >= kWidth || y >= kHeight)
            {
                continue;
            }
            for (UInt32 channel = 0u; channel < 3u; ++channel)
            {
                const Float32 reference = texels[(static_cast<USize>(y) * kWidth + x) * 4u + channel];
                const Float32 decoded = simd::detail::halfToFloat(rgb[i * 3u + channel]);
                squaredError += static_cast<Float64>((decoded - reference) * (decoded - reference));
                ++sampleCount;
            }
        }
    }
    const Float64 psnr = 10.0 * std::log10(16.0 * 16.0 / (squaredError / static_cast<Float64>(sampleCount)));
    EXPECT_GT(psnr, 35.0);   // Peak 16: HDR error measured at the brightest exposure.
}

TEST(TextureEncodeTest, ASTCMeetsQualityBarPerBlockSize)
{
    const gp::Vector<Float32> texels = makeTestImage();
    const gp::Vector<UInt8> reference = toBytes(texels);
    const math::PixelFormat formats[2]{ math::PixelFormat::ASTC_4x4_UNorm, math::PixelFormat::ASTC_6x6_UNorm };
    const Float64 minimumPSNR[2]{ 40.0, 34.0 };   // 8 bpp vs 3.56 bpp.
    for (UInt32 f = 0u; f < 2u; ++f)
    {
        gp::Vector<UInt8> encoded{};
        encodeAndCheckSize(formats[f], texels, encoded);
        const math::PixelFormatInfo& info = math::getPixelFormatInfo(formats[f]);

        astcenc_config config{};
        ASSERT_EQ(
            astcenc_config_init(
                ASTCENC_PRF_LDR,
                info.blockSizeX,
                info.blockSizeY,
                1u,
                ASTCENC_PRE_FASTEST,
                ASTCENC_FLG_DECOMPRESS_ONLY,
                &config
            ),
            ASTCENC_SUCCESS
        );
        astcenc_context* context = nullptr;
        ASSERT_EQ(astcenc_context_alloc(&config, 1u, &context), ASTCENC_SUCCESS);
        gp::Vector<UInt8> decoded{};
        decoded.resize(reference.size());
        void* slice = decoded.data();
        astcenc_image image{ kWidth, kHeight, 1u, ASTCENC_TYPE_U8, &slice };
        const astcenc_swizzle swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
        EXPECT_EQ(
            astcenc_decompress_image(context, encoded.data(), encoded.size(), &image, &swizzle, 0u), ASTCENC_SUCCESS
        );
        astcenc_context_free(context);
        EXPECT_GT(computePSNR(reference, decoded, 4u), minimumPSNR[f]) << "format " << f;
    }
}

TEST(TextureEncodeTest, UnsupportedFormatIsRejected)
{
    const gp::Vector<Float32> texels = makeTestImage();
    gp::Vector<UInt8> encoded{};
    EXPECT_FALSE(encodeTexels(texels.data(), kWidth, kHeight, math::PixelFormat::Unknown, false, encoded));
}

TEST(TextureEncodeTest, ParallelJobSystemMatchesSingleThreadedOutput)
{
    const gp::Vector<Float32> texels = makeTestImage();

    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 4u;
    gp::thread::JobSystem jobSystem{};
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);

    const math::PixelFormat formats[3]{ math::PixelFormat::BC7_UNorm,
                                        math::PixelFormat::BC5_UNorm,
                                        math::PixelFormat::ASTC_4x4_UNorm };
    for (const math::PixelFormat format: formats)
    {
        gp::Vector<UInt8> serialBytes{};
        gp::Vector<UInt8> parallelBytes{};
        ASSERT_TRUE(encodeTexels(texels.data(), kWidth, kHeight, format, false, serialBytes, 0.1f, nullptr));
        ASSERT_TRUE(encodeTexels(texels.data(), kWidth, kHeight, format, false, parallelBytes, 0.1f, &jobSystem));
        ASSERT_EQ(parallelBytes.size(), serialBytes.size());
        EXPECT_EQ(gp::memory::compareMemory(parallelBytes.data(), serialBytes.data(), serialBytes.size()), 0);
    }

    jobSystem.shutdown();
}

}   // namespace gp::cooker::tests
