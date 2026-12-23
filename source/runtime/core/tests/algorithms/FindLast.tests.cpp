// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/FindLast.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

template <typename T>
class FindLastTest : public ::testing::Test
{};

using FindLastTypes = ::testing::Types<gp::UInt8, gp::UInt16, gp::UInt32, gp::UInt64, gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(FindLastTest, FindLastTypes);

TYPED_TEST(FindLastTest, ReturnsLastMatchAtEveryPosition)
{
    constexpr gp::USize kCount = 200u;
    TypeParam items[kCount]{};
    const TypeParam value = static_cast<TypeParam>(7);

    EXPECT_EQ(findLast(items, kCount, value), kCount);
    for (gp::USize i = 0u; i < kCount; ++i)
    {
        items[i] = value;
        EXPECT_EQ(findLast(items, kCount, value), i);
        items[i] = static_cast<TypeParam>(0);
    }
    for (gp::USize i = 0u; i < kCount; ++i)
    {
        // Earlier matches are kept: the last one must win.
        items[i] = value;
        EXPECT_EQ(findLast(items, kCount, value), i);
    }
}

TEST(FindLastIfTest, ReturnsLastMatchOrCount)
{
    const gp::Int32 items[]{ 2, 4, 5, 7 };
    const auto isEven = [](const gp::Int32& item) -> bool
    {
        return item % 2 == 0;
    };
    EXPECT_EQ(findLastIf(items, 4u, isEven), 1u);
    EXPECT_EQ(findLastIf(items + 2, 2u, isEven), 2u);
}

}   // namespace gp::algorithm::tests
