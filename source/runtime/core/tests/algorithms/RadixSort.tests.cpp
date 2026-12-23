// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/RadixSort.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

namespace
{

struct DrawItem
{
    gp::UInt64 sortKey;
    gp::UInt32 order;
};

/// @brief Sorts keys masked by `keyMask` and checks order, stability and content.
void checkRadixSort(const gp::UInt64 keyMask)
{
    constexpr gp::UInt32 kCount = 1000u;
    DrawItem items[kCount];
    DrawItem scratch[kCount];
    gp::UInt64 state = 1u;
    gp::UInt64 expectedSum = 0u;
    for (gp::UInt32 i = 0u; i < kCount; ++i)
    {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        items[i] = DrawItem{ (state ^ (state >> 32u)) & keyMask, i };
        expectedSum += items[i].sortKey;
    }

    radixSort(
        items,
        kCount,
        scratch,
        [](const DrawItem& item) -> gp::UInt64
    {
        return item.sortKey;
    }
    );

    gp::UInt64 sum = items[0].sortKey;
    for (gp::UInt32 i = 1u; i < kCount; ++i)
    {
        ASSERT_LE(items[i - 1u].sortKey, items[i].sortKey);
        if (items[i - 1u].sortKey == items[i].sortKey)
        {
            ASSERT_LT(items[i - 1u].order, items[i].order);
        }
        sum += items[i].sortKey;
    }
    EXPECT_EQ(sum, expectedSum);
}

}   // namespace

/// @brief The masks give an even, an odd and a zero number of executed passes, so both buffers end up as the source.
TEST(RadixSortTest, SortsStablyForAnyNumberOfPasses)
{
    checkRadixSort(~0ull);
    checkRadixSort(0xFFull);
    checkRadixSort(0xFF00FF0000FFull);
    checkRadixSort(0ull);
}

/// @brief A one-byte key takes a single pass, and an empty range has no first key to read.
TEST(RadixSortTest, AcceptsNarrowKeysAndEmptyRanges)
{
    const auto identity = [](const gp::UInt8& item) -> gp::UInt8
    {
        return item;
    };
    gp::UInt8 items[]{ 200u, 3u, 255u, 0u };
    gp::UInt8 scratch[4];
    radixSort(items, 4u, scratch, identity);
    EXPECT_EQ(items[0], 0u);
    EXPECT_EQ(items[1], 3u);
    EXPECT_EQ(items[2], 200u);
    EXPECT_EQ(items[3], 255u);
    radixSort(static_cast<gp::UInt8*>(nullptr), 0u, static_cast<gp::UInt8*>(nullptr), identity);
}

}   // namespace gp::algorithm::tests
