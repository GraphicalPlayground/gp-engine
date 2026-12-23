// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Fill.hpp"
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

TEST(FillTest, AcceptsAValueFromInsideTheRange)
{
    gp::UInt32 items[]{ 1u, 2u, 3u, 4u };
    fill(items, 3u, items[1]);
    EXPECT_EQ(items[0], 2u);
    EXPECT_EQ(items[2], 2u);
    EXPECT_EQ(items[3], 4u);

    gp::String names[]{ gp::String("a"), gp::String("b") };
    fill(names, 2u, names[1]);
    EXPECT_EQ(names[0], gp::String("b"));
    EXPECT_EQ(names[1], gp::String("b"));
}

}   // namespace gp::algorithm::tests
