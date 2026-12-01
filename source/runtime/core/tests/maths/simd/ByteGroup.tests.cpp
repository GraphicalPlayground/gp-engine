// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/byte/ByteGroup.hpp"
#include <gtest/gtest.h>

namespace gp::simd::tests
{

TEST(ByteGroupTest, LoadStoreAndSet1)
{
    gp::Int8 src[kByteGroupWidth]{};
    gp::Int8 dst[kByteGroupWidth]{};
    for (gp::USize i = 0u; i < kByteGroupWidth; ++i)
    {
        src[i] = static_cast<gp::Int8>(i - 4);
    }

    const ByteGroup loaded = byteGroupLoad(src);
    byteGroupStore(loaded, dst);
    for (gp::USize i = 0u; i < kByteGroupWidth; ++i)
    {
        EXPECT_EQ(dst[i], src[i]);
    }

    const ByteGroup filled = byteGroupSet1(static_cast<gp::Int8>(42));
    byteGroupStore(filled, dst);
    for (gp::USize i = 0u; i < kByteGroupWidth; ++i)
    {
        EXPECT_EQ(dst[i], static_cast<gp::Int8>(42));
    }
}

TEST(ByteGroupTest, MatchEqualLessThanNonNegativeAndLeadingCount)
{
    gp::Int8 bytes[kByteGroupWidth]{};
    for (gp::USize i = 0u; i < kByteGroupWidth; ++i)
    {
        bytes[i] = static_cast<gp::Int8>(-128);
    }
    bytes[2] = static_cast<gp::Int8>(-2);
    bytes[3] = static_cast<gp::Int8>(-1);
    bytes[4] = static_cast<gp::Int8>(0x2A);
    bytes[6] = static_cast<gp::Int8>(0x2A);

    const ByteGroup g = byteGroupLoad(bytes);

    // MatchEqual for 0x2A -> lanes 4 and 6
    const ByteGroupMaskType eqMask = byteGroupMatchEqual(g, static_cast<gp::Int8>(0x2A));
    const gp::UInt32 firstIdx = static_cast<gp::UInt32>(gp::math::countTrailingZeros(eqMask)) >> kByteGroupMaskShift;
    EXPECT_EQ(firstIdx, 4u);

    // MatchLessThan(-1) -> lanes 0, 1, 2 (Empty/Deleted), stops at lane 3 (Sentinel -1)
    const ByteGroupMaskType ltMask = byteGroupMatchLessThan(g, static_cast<gp::Int8>(-1));
    EXPECT_EQ(byteGroupCountLeadingMatches(ltMask), 3u);

    // MatchNonNegative -> lanes 4 and 6
    const ByteGroupMaskType nonNegMask = byteGroupMatchNonNegative(g);
    EXPECT_EQ(nonNegMask, eqMask);
}

TEST(ByteGroupTest, SelectNegative)
{
    gp::Int8 bytes[kByteGroupWidth]{};
    for (gp::USize i = 0u; i < kByteGroupWidth; ++i)
    {
        bytes[i] = (i % 2u == 0u) ? static_cast<gp::Int8>(-128) : static_cast<gp::Int8>(17);
    }

    const ByteGroup g = byteGroupLoad(bytes);
    const ByteGroup selected = byteGroupSelectNegative(g, static_cast<gp::Int8>(-128), static_cast<gp::Int8>(-2));

    gp::Int8 out[kByteGroupWidth]{};
    byteGroupStore(selected, out);
    for (gp::USize i = 0u; i < kByteGroupWidth; ++i)
    {
        const gp::Int8 expected = (i % 2u == 0u) ? static_cast<gp::Int8>(-128) : static_cast<gp::Int8>(-2);
        EXPECT_EQ(out[i], expected);
    }
}

}   // namespace gp::simd::tests
