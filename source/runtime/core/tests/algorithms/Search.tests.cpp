// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Search.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

/// @brief Compares against a naive scan on a two-letter alphabet, where false starts are everywhere.
TEST(SearchTest, MatchesNaiveScan)
{
    constexpr gp::USize kCount = 300u;
    char text[kCount];
    gp::UInt32 state = 1u;
    for (char& character: text)
    {
        state = state * 1664525u + 1013904223u;
        character = ((state >> 16u) % 8u == 0u) ? 'b' : 'a';
    }

    for (gp::USize needleStart = 0u; needleStart < kCount; ++needleStart)
    {
        for (gp::USize length = 1u; length <= 20u && needleStart + length <= kCount; ++length)
        {
            gp::USize expected = 0u;
            while (!equal(text + expected, text + needleStart, length))
            {
                ++expected;
            }
            ASSERT_EQ(search(text, kCount, text + needleStart, length), expected);
        }
    }
}

TEST(SearchTest, ReturnsCountWhenAbsent)
{
    const gp::UInt32 items[]{ 1u, 2u, 3u };
    const gp::UInt32 needle[]{ 3u, 4u, 5u, 6u };
    EXPECT_EQ(search(items, 3u, needle, 1u), 2u);
    EXPECT_EQ(search(items, 3u, needle, 2u), 3u);
    EXPECT_EQ(search(items, 3u, needle, 4u), 3u);
}

static_assert(gp::StringView("shader texture").find("tex") == 7u, "search must be usable at compile time.");

}   // namespace gp::algorithm::tests
