// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/GoldenBytes.hpp"
#include "texture/TextureLayout.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsTextureTest, TextureLayoutHeaderAndMipEntryGoldenBytes)
{
    TextureLayoutHeader header{};
    header.width = 2048u;
    header.height = 1024u;
    header.depthOrArraySize = 6u;
    header.format = math::PixelFormat::BC7_UNorm;
    header.dimension = TextureDimension::TextureCube;
    header.usage = TextureUsage::HDR;
    header.flags = TextureLayoutFlags::SRGB;
    header.mipCount = 12u;
    header.firstTailMip = 5u;

    GoldenBytes()
        .u32(2048u)
        .u32(1024u)
        .u32(6u)
        .u8(static_cast<UInt8>(math::PixelFormat::BC7_UNorm))
        .u8(3u)
        .u8(3u)
        .u8(1u)
        .u8(12u)
        .u8(5u)
        .zeros(6u)
        .expectMatches(header);

    GoldenBytes().u64(0x0102030405060708ull).u64(65536u).expectMatches(MipEntry{ 0x0102030405060708ull, 65536u });
}

TEST(LayoutsTextureTest, FullMipCountUsesLargestDimension)
{
    EXPECT_EQ(computeFullMipCount(TextureDimension::Texture2D, 1u, 1u, 1u), 1u);
    EXPECT_EQ(computeFullMipCount(TextureDimension::Texture2D, 2048u, 2048u, 1u), 12u);
    EXPECT_EQ(computeFullMipCount(TextureDimension::Texture2D, 300u, 17u, 1u), 9u);
    // Array layers never shrink, so they do not lengthen the chain; a volume's depth does.
    EXPECT_EQ(computeFullMipCount(TextureDimension::Texture2DArray, 4u, 4u, 512u), 3u);
    EXPECT_EQ(computeFullMipCount(TextureDimension::Texture3D, 4u, 4u, 512u), 10u);
    EXPECT_EQ(computeFullMipCount(TextureDimension::Texture2D, 0u, 4u, 1u), 0u);
}

TEST(LayoutsTextureTest, MipTailStartsAtFirstMipBelow64KiB)
{
    // BC7 is 1 byte per texel: 2048^2 = 4 MiB, 1 MiB, 256 KiB, 64 KiB (not below the limit), then 16 KiB.
    TextureLayoutHeader bc7{};
    bc7.width = 2048u;
    bc7.height = 2048u;
    bc7.format = math::PixelFormat::BC7_UNorm;
    bc7.mipCount = static_cast<UInt8>(computeFullMipCount(bc7.dimension, bc7.width, bc7.height, 1u));
    EXPECT_EQ(computeMipByteSize(bc7, 3u), kMipTailMaxBytes);
    EXPECT_EQ(computeFirstTailMip(bc7), 4u);
    // Blocks stay 4x4: the 1x1 mip still costs one 16-byte block.
    EXPECT_EQ(computeMipByteSize(bc7, 11u), 16u);

    // A cube multiplies every mip by its 6 faces, pushing the tail one mip further.
    TextureLayoutHeader cube = bc7;
    cube.dimension = TextureDimension::TextureCube;
    cube.depthOrArraySize = 6u;
    EXPECT_EQ(computeMipByteSize(cube, 4u), 6u * 16u * 1024u);
    EXPECT_EQ(computeFirstTailMip(cube), 5u);

    // A volume shrinks in depth too: 64^3 RGBA8 = 1 MiB, 128 KiB, then 16 KiB.
    TextureLayoutHeader volume{};
    volume.width = 64u;
    volume.height = 64u;
    volume.depthOrArraySize = 64u;
    volume.dimension = TextureDimension::Texture3D;
    volume.format = math::PixelFormat::R8G8B8A8_UNorm;
    volume.mipCount = 7u;
    EXPECT_EQ(computeMipByteSize(volume, 1u), 128u * 1024u);
    EXPECT_EQ(computeFirstTailMip(volume), 2u);

    // A small texture is all tail; a truncated chain whose mips are all large has none.
    TextureLayoutHeader small = bc7;
    small.width = 64u;
    small.height = 64u;
    EXPECT_EQ(computeFirstTailMip(small), 0u);

    TextureLayoutHeader truncated = bc7;
    truncated.mipCount = 2u;
    EXPECT_EQ(computeFirstTailMip(truncated), 2u);
}

}   // namespace gp::rendercore::tests
