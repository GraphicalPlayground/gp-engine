// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Reverse.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

TEST(ReverseTest, HandlesOddEvenAndEmptyRanges)
{
    gp::Int32 items[]{ 0, 1, 2, 3, 4 };
    reverse(items, 5u);
    reverse(items, 2u);
    reverse(items, 0u);

    const gp::Int32 expected[]{ 3, 4, 2, 1, 0 };
    for (gp::USize i = 0u; i < 5u; ++i)
    {
        EXPECT_EQ(items[i], expected[i]);
    }
}

}   // namespace gp::algorithm::tests
