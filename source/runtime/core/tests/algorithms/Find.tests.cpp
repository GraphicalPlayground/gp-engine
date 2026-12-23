// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Find.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

template <typename T>
class FindTest : public ::testing::Test
{};

using FindTypes = ::testing::Types<gp::UInt8, gp::UInt16, gp::UInt32, gp::UInt64, gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(FindTest, FindTypes);

/// @brief Places the match at every position, so the block scan and the scalar tail are both covered.
TYPED_TEST(FindTest, ReturnsFirstMatchAtEveryPosition)
{
    // Short lengths take different paths (scalar, one or two registers): check a lone match in each.
    for (gp::USize count = 1u; count <= 140u; ++count)
    {
        TypeParam shortItems[141u]{};
        shortItems[count] = static_cast<TypeParam>(7);
        ASSERT_EQ(find(shortItems, count, static_cast<TypeParam>(7)), count);
        for (gp::USize i = 0u; i < count; ++i)
        {
            shortItems[i] = static_cast<TypeParam>(7);
            ASSERT_EQ(find(shortItems, count, static_cast<TypeParam>(7)), i);
            shortItems[i] = static_cast<TypeParam>(0);
        }
    }

    constexpr gp::USize kCount = 200u;
    TypeParam items[kCount]{};
    const TypeParam value = static_cast<TypeParam>(7);

    EXPECT_EQ(find(items, kCount, value), kCount);
    for (gp::USize i = 0u; i < kCount; ++i)
    {
        items[i] = value;
        EXPECT_EQ(find(items, kCount, value), i);
        items[i] = static_cast<TypeParam>(0);
    }
    for (gp::USize i = kCount; i > 0u; --i)
    {
        // Later matches are kept: the first one must win.
        items[i - 1u] = value;
        EXPECT_EQ(find(items, kCount, value), i - 1u);
        EXPECT_EQ(find(items, i - 1u, value), i - 1u);
    }
}

TEST(FindIfTest, ReturnsFirstMatchOrCount)
{
    const gp::Int32 items[]{ 1, 3, 4, 6 };
    const auto isEven = [](const gp::Int32& item) -> bool
    {
        return item % 2 == 0;
    };
    EXPECT_EQ(findIf(items, 4u, isEven), 2u);
    EXPECT_EQ(findIf(items, 2u, isEven), 2u);
    EXPECT_EQ(find(static_cast<const gp::Int32*>(nullptr), 0u, 1), 0u);
}

consteval bool testConstexprFind()
{
    gp::UInt8 items[100]{};
    items[90] = 1u;
    return find(items, 100u, gp::UInt8{ 1u }) == 90u;
}

static_assert(testConstexprFind(), "find must be usable at compile time.");

}   // namespace gp::algorithm::tests
