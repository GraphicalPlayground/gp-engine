// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "io/AssetCompression.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

namespace gp::asset::tests
{

TEST(AssetCompressionTest, RoundTripsZstdFrameAndShrinksRepetitiveData)
{
    constexpr USize kRawSize = 32768u;
    gp::Vector<UInt8> raw{};
    raw.resizeUninitialized(kRawSize);
    for (USize i = 0u; i < kRawSize; ++i)
    {
        raw[i] = static_cast<UInt8>((i / 16u) ^ (i & 0x0Fu));
    }

    gp::Vector<UInt8> compressed{};
    ASSERT_TRUE(compressZstd(gp::ConstVectorView<UInt8>(raw.data(), raw.size()), compressed));
    EXPECT_GT(compressed.size(), 0u);
    EXPECT_LT(compressed.size(), raw.size());

    gp::Vector<UInt8> decoded{};
    ASSERT_TRUE(decompressZstd(gp::ConstVectorView<UInt8>(compressed.data(), compressed.size()), raw.size(), decoded));
    ASSERT_EQ(decoded.size(), raw.size());
    EXPECT_EQ(gp::memory::compareMemory(decoded.data(), raw.data(), raw.size()), 0);
}

TEST(AssetCompressionTest, RejectsEmptyCorruptOrSizeMismatchedFrames)
{
    gp::Vector<UInt8> compressed{};
    EXPECT_FALSE(compressZstd(gp::ConstVectorView<UInt8>(), compressed));

    gp::Vector<UInt8> raw{};
    raw.resize(4096u, 0x3Cu);
    ASSERT_TRUE(compressZstd(gp::ConstVectorView<UInt8>(raw.data(), raw.size()), compressed));

    gp::Vector<UInt8> decoded{};
    // Wrong expected raw size.
    EXPECT_FALSE(
        decompressZstd(gp::ConstVectorView<UInt8>(compressed.data(), compressed.size()), raw.size() + 1u, decoded)
    );
    EXPECT_TRUE(decoded.isEmpty());

    // Zero expected raw size.
    EXPECT_FALSE(decompressZstd(gp::ConstVectorView<UInt8>(compressed.data(), compressed.size()), 0u, decoded));

    // Corrupt frame bytes.
    compressed[compressed.size() / 2u] ^= 0xFFu;
    EXPECT_FALSE(decompressZstd(gp::ConstVectorView<UInt8>(compressed.data(), compressed.size()), raw.size(), decoded));
    EXPECT_TRUE(decoded.isEmpty());
}

}   // namespace gp::asset::tests
