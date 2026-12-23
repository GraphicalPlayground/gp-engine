// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Count.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

template <typename T>
class CountTest : public ::testing::Test
{};

using CountTypes = ::testing::Types<gp::UInt8, gp::UInt16, gp::UInt32, gp::UInt64, gp::Float32>;
TYPED_TEST_SUITE(CountTest, CountTypes);

/// @brief Goes past 255 matches, where a counter as narrow as the element would wrap around.
TYPED_TEST(CountTest, CountsEveryLengthWithoutOverflow)
{
    constexpr gp::USize kCount = 600u;
    TypeParam items[kCount]{};
    const TypeParam zero = static_cast<TypeParam>(0);
    items[400] = static_cast<TypeParam>(1);
    items[500] = static_cast<TypeParam>(1);
    for (gp::USize length = 0u; length <= kCount; ++length)
    {
        const gp::USize others = (length > 400u ? 1u : 0u) + (length > 500u ? 1u : 0u);
        ASSERT_EQ(count(items, length, zero), length - others);
    }
}

TEST(CountIfTest, CountsMatchingElements)
{
    const gp::Int32 items[]{ 1, 2, 3, 4, 6 };
    const auto isEven = [](const gp::Int32& item) -> bool
    {
        return item % 2 == 0;
    };
    EXPECT_EQ(countIf(items, 5u, isEven), 3u);
}

}   // namespace gp::algorithm::tests
