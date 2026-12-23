// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Equal.hpp"
#include "CoreMinimal.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

template <typename T>
class EqualTypedTest : public ::testing::Test
{};

using EqualTypes = ::testing::Types<gp::UInt8, gp::UInt32, gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(EqualTypedTest, EqualTypes);

/// @brief Places a single difference at every position, so blocks and tail are both covered.
TYPED_TEST(EqualTypedTest, DetectsADifferenceAtEveryPosition)
{
    constexpr gp::USize kCount = 70u;
    const TypeParam lhs[kCount]{};
    TypeParam rhs[kCount]{};
    EXPECT_TRUE(equal(lhs, rhs, kCount));
    EXPECT_TRUE(equal(static_cast<const TypeParam*>(nullptr), rhs, 0u));
    for (gp::USize i = 0u; i < kCount; ++i)
    {
        rhs[i] = static_cast<TypeParam>(1);
        EXPECT_FALSE(equal(lhs, rhs, kCount)) << i;
        EXPECT_TRUE(equal(lhs, rhs, i)) << i;
        rhs[i] = static_cast<TypeParam>(0);
    }
}

/// @brief Floating-point equality is not bitwise: `-0 == +0` and `NaN != NaN`.
TEST(EqualTest, KeepsFloatingPointSemantics)
{
    // 20 elements: one block of 16, then a tail.
    gp::Float32 lhs[20]{};
    gp::Float32 rhs[20]{};
    rhs[3] = -0.0f;
    rhs[18] = -0.0f;
    EXPECT_TRUE(equal(lhs, rhs, 20u));

    lhs[3] = gp::NumericLimits<gp::Float32>::quietNaN();
    EXPECT_FALSE(equal(lhs, lhs, 20u));
}

}   // namespace gp::algorithm::tests
