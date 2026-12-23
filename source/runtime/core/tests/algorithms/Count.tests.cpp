// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Count.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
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

/// @brief Goes past the number of matches the narrow SIMD counters can hold before being widened.
TEST(CountLargeTest, DoesNotOverflowOnLargeRanges)
{
    gp::Vector<gp::UInt8> bytes(100000u);
    EXPECT_EQ(count(bytes.data(), bytes.size(), gp::UInt8{ 0u }), 100000u);

    gp::Vector<gp::UInt16> shorts(5000000u);
    EXPECT_EQ(count(shorts.data(), shorts.size(), gp::UInt16{ 0u }), 5000000u);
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
