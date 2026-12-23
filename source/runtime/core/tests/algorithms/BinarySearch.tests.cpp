// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/BinarySearch.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

/// @brief Compares every size and every searched value against a linear scan.
TEST(BinarySearchTest, MatchesLinearScanForEverySizeAndValue)
{
    constexpr gp::USize kMaxCount = 40u;
    const auto isLess = [](const gp::Int32& lhs, const gp::Int32& rhs) -> bool
    {
        return lhs < rhs;
    };

    gp::Int32 items[kMaxCount];
    for (gp::USize i = 0u; i < kMaxCount; ++i)
    {
        items[i] = static_cast<gp::Int32>(i / 3u) * 2;   // 0 0 0 2 2 2 4 ...: duplicates and gaps.
    }

    for (gp::USize count = 0u; count <= kMaxCount; ++count)
    {
        for (gp::Int32 value = -1; value < 30; ++value)
        {
            gp::USize lower = 0u;
            while (lower < count && items[lower] < value)
            {
                ++lower;
            }
            gp::USize upper = lower;
            while (upper < count && items[upper] == value)
            {
                ++upper;
            }
            ASSERT_EQ(lowerBound(items, count, value, isLess), lower);
            ASSERT_EQ(upperBound(items, count, value, isLess), upper);
            ASSERT_EQ(binarySearch(items, count, value, isLess), lower != upper ? lower : count);
        }
    }
}

consteval bool testConstexprLowerBound()
{
    const gp::Int32 items[]{ 1, 3, 3, 7 };
    const auto isLess = [](const gp::Int32& lhs, const gp::Int32& rhs) -> bool
    {
        return lhs < rhs;
    };
    return lowerBound(items, 4u, 3, isLess) == 1u && upperBound(items, 4u, 3, isLess) == 3u;
}

static_assert(testConstexprLowerBound(), "Binary searches must be usable at compile time.");

}   // namespace gp::algorithm::tests
