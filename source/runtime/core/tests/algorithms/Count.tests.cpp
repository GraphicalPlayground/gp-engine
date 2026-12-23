// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Count.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

TEST(CountTest, CountsValuesAndPredicates)
{
    gp::UInt8 items[600]{};
    for (gp::USize i = 0u; i < 600u; i += 2u)
    {
        items[i] = 1u;
    }

    // More matches than a UInt8 can hold: the counter must not have the width of the element.
    EXPECT_EQ(count(items, 600u, gp::UInt8{ 1u }), 300u);
    EXPECT_EQ(count(items, 0u, gp::UInt8{ 1u }), 0u);
    EXPECT_EQ(
        countIf(
            items,
            599u,
            [](const gp::UInt8& item) -> bool
    {
        return item == 0u;
    }
        ),
        299u
    );
}

}   // namespace gp::algorithm::tests
