// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Unique.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

TEST(UniqueTest, KeepsTheFirstOfEachRun)
{
    gp::Int32 items[]{ 1, 1, 2, 3, 3, 3, 1 };
    ASSERT_EQ(unique(items, 7u), 4u);
    EXPECT_EQ(items[0], 1);
    EXPECT_EQ(items[1], 2);
    EXPECT_EQ(items[2], 3);
    EXPECT_EQ(items[3], 1);
    EXPECT_EQ(unique(items, 0u), 0u);
}

}   // namespace gp::algorithm::tests
