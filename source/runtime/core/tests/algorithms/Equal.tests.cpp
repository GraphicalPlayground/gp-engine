// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Equal.hpp"
#include "CoreMinimal.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::algorithm::tests
{

TEST(EqualTest, ComparesIntegersAndEmptyRanges)
{
    const gp::UInt32 lhs[]{ 1u, 2u, 3u };
    const gp::UInt32 rhs[]{ 1u, 2u, 4u };
    EXPECT_TRUE(equal(lhs, rhs, 2u));
    EXPECT_FALSE(equal(lhs, rhs, 3u));
    EXPECT_TRUE(equal(static_cast<const gp::UInt32*>(nullptr), rhs, 0u));
}

/// @brief Floating-point equality is not bitwise: `-0 == +0` and `NaN != NaN`.
TEST(EqualTest, KeepsFloatingPointSemantics)
{
    const gp::Float32 positiveZero[]{ 0.0f };
    const gp::Float32 negativeZero[]{ -0.0f };
    const gp::Float32 notANumber[]{ gp::NumericLimits<gp::Float32>::quietNaN() };
    EXPECT_TRUE(equal(positiveZero, negativeZero, 1u));
    EXPECT_FALSE(equal(notANumber, notANumber, 1u));
}

}   // namespace gp::algorithm::tests
