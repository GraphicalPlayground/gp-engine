// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Unique.hpp"
#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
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

template <typename T>
class UniqueTypedTest : public ::testing::Test
{};

using UniqueTypedTestTypes = ::testing::Types<gp::UInt8, gp::UInt16, gp::Int32, gp::UInt64, gp::Float32>;
TYPED_TEST_SUITE(UniqueTypedTest, UniqueTypedTestTypes);

/// @brief Compares with a naive scan for every length, on runs of random length, between two guard elements.
TYPED_TEST(UniqueTypedTest, MatchesNaiveScanForEveryLength)
{
    constexpr gp::USize kMaxCount = 200u;
    const TypeParam guard = static_cast<TypeParam>(99);
    // From mostly duplicates to none.
    for (const gp::UInt32 distinctCount: { 1u, 2u, 5u, 90u })
    {
        gp::UInt32 state = 1u;
        for (gp::USize count = 0u; count <= kMaxCount; ++count)
        {
            TypeParam items[kMaxCount + 2u]{};
            TypeParam expected[kMaxCount]{};
            gp::USize expectedCount = 0u;
            items[0] = guard;
            items[count + 1u] = guard;
            for (gp::USize i = 0u; i < count; ++i)
            {
                state = state * 1664525u + 1013904223u;
                const TypeParam item = static_cast<TypeParam>((state >> 16u) % distinctCount);
                items[i + 1u] = item;
                if (expectedCount == 0u || !(expected[expectedCount - 1u] == item))
                {
                    expected[expectedCount] = item;
                    ++expectedCount;
                }
            }

            ASSERT_EQ(unique(items + 1, count), expectedCount) << "count " << count;
            ASSERT_TRUE(items[0] == guard && items[count + 1u] == guard) << "count " << count;
            for (gp::USize i = 0u; i < expectedCount; ++i)
            {
                ASSERT_TRUE(items[i + 1u] == expected[i]) << "count " << count << ", index " << i;
            }
        }
    }
}

/// @brief Types without a branchless path go through moves.
TEST(UniqueTest, MovesNonTrivialElements)
{
    gp::Vector<gp::String> names;
    names.pushBack(gp::String("a"));
    names.pushBack(gp::String("a"));
    names.pushBack(gp::String("b"));
    ASSERT_EQ(unique(names.data(), names.size()), 2u);
    EXPECT_EQ(names[0], gp::String("a"));
    EXPECT_EQ(names[1], gp::String("b"));
}

}   // namespace gp::algorithm::tests
