// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/packing/NormalizedPacking.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

static_assert(toUNorm<UInt8>(1.0f) == 255u && toUNorm<UInt16>(1.0f) == 65535u, "UNorm max must map to 1.");
static_assert(toSNorm<Int16>(-1.0f) == -32767 && toSNorm<Int8>(1.0f) == 127, "SNorm range must be symmetric.");
static_assert(fromSNorm<Int16>(toSNorm<Int16>(0.0f)) == 0.0f, "SNorm zero must be exact.");

TEST(NormalizedPackingTest, UNormEndpointsAndRounding)
{
    EXPECT_EQ(toUNorm<UInt8>(0.0f), 0u);
    EXPECT_EQ(toUNorm<UInt8>(1.0f), 255u);
    EXPECT_EQ(toUNorm<UInt8>(0.5f), 128u);   // 127.5 rounds up.
    EXPECT_EQ(toUNorm<UInt16>(0.0f), 0u);
    EXPECT_EQ(toUNorm<UInt16>(1.0f), 65535u);
    EXPECT_EQ(toUNorm<UInt16>(0.25f), 16384u);   // 16383.75 rounds up.
}

TEST(NormalizedPackingTest, UNormClampsOutOfRangeAndNaN)
{
    EXPECT_EQ(toUNorm<UInt8>(-3.0f), 0u);
    EXPECT_EQ(toUNorm<UInt8>(7.0f), 255u);
    EXPECT_EQ(toUNorm<UInt16>(gp::NumericLimits<Float32>::quietNaN()), 0u);
    EXPECT_EQ(toUNorm<UInt16>(gp::NumericLimits<Float32>::infinity()), 65535u);
}

TEST(NormalizedPackingTest, UNorm16RoundTripErrorIsHalfStep)
{
    constexpr Float32 kHalfStep = 0.5f / 65535.0f;
    for (UInt32 index = 0; index <= 1000u; ++index)
    {
        const Float32 value = static_cast<Float32>(index) / 1000.0f;
        EXPECT_NEAR(fromUNorm(toUNorm<UInt16>(value)), value, kHalfStep + 1.0e-7f) << value;
    }
}

TEST(NormalizedPackingTest, UNormDecodeIsExactAtEveryCode)
{
    for (UInt32 bits = 0; bits <= 255u; ++bits)
    {
        EXPECT_EQ(toUNorm<UInt8>(fromUNorm(static_cast<UInt8>(bits))), bits);
    }
}

TEST(NormalizedPackingTest, SNormEndpointsAndRounding)
{
    EXPECT_EQ(toSNorm<Int16>(0.0f), 0);
    EXPECT_EQ(toSNorm<Int16>(-0.0f), 0);
    EXPECT_EQ(toSNorm<Int16>(1.0f), 32767);
    EXPECT_EQ(toSNorm<Int16>(-1.0f), -32767);
    EXPECT_EQ(toSNorm<Int8>(0.5f), 64);     // 63.5 rounds away from zero.
    EXPECT_EQ(toSNorm<Int8>(-0.5f), -64);   // Symmetric with the positive side.
}

TEST(NormalizedPackingTest, SNormClampsOutOfRangeAndNaN)
{
    EXPECT_EQ(toSNorm<Int16>(-5.0f), -32767);
    EXPECT_EQ(toSNorm<Int16>(5.0f), 32767);
    EXPECT_EQ(toSNorm<Int16>(-gp::NumericLimits<Float32>::infinity()), -32767);
    EXPECT_EQ(toSNorm<Int16>(gp::NumericLimits<Float32>::quietNaN()), 0);
}

TEST(NormalizedPackingTest, SNormMostNegativeCodeDecodesToMinusOne)
{
    EXPECT_FLOAT_EQ(fromSNorm<Int16>(-32768), -1.0f);
    EXPECT_FLOAT_EQ(fromSNorm<Int16>(-32767), -1.0f);
    EXPECT_FLOAT_EQ(fromSNorm<Int8>(-128), -1.0f);
}

TEST(NormalizedPackingTest, SNorm16RoundTripErrorIsHalfStep)
{
    constexpr Float32 kHalfStep = 0.5f / 32767.0f;
    for (Int32 index = -1000; index <= 1000; ++index)
    {
        const Float32 value = static_cast<Float32>(index) / 1000.0f;
        EXPECT_NEAR(fromSNorm(toSNorm<Int16>(value)), value, kHalfStep + 1.0e-7f) << value;
    }
}

}   // namespace gp::math::tests
