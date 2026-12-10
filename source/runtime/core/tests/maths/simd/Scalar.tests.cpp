// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "maths/simd/scalar/ScalarD.hpp"
#include "maths/simd/scalar/ScalarF.hpp"
#include "maths/simd/SimdTraits.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::simd::tests
{

namespace
{

template <typename InRealType>
struct ScalarTestTolerance;

template <>
struct ScalarTestTolerance<gp::Float32>
{
    static constexpr gp::Float32 kTrigTol = 1.0e-5f;
    static constexpr gp::Float32 kExpLogTol = 1.0e-5f;
    static constexpr gp::Float32 kLargeNoFrac = 8388608.0f;
};

template <>
struct ScalarTestTolerance<gp::Float64>
{
    static constexpr gp::Float64 kTrigTol = 1.0e-12;
    static constexpr gp::Float64 kExpLogTol = 1.0e-12;
    static constexpr gp::Float64 kLargeNoFrac = 4503599627370496.0;
};

template <typename InRealType>
class ScalarTypedTest : public ::testing::Test
{};

using ScalarRealTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(ScalarTypedTest, ScalarRealTypes);

}   // namespace

TYPED_TEST(ScalarTypedTest, LoadStoreCastAndArithmetic)
{
    using Real = TypeParam;
    using SimdScalar = typename SimdTraits<Real>::Scalar;

    const Real src = static_cast<Real>(3.5);
    const SimdScalar s = scalarLoadAsScalar(&src);
    EXPECT_NEAR(scalarCast(s), src, static_cast<Real>(0.0));

    Real stored = static_cast<Real>(0.0);
    scalarStore(s, &stored);
    EXPECT_NEAR(stored, src, static_cast<Real>(0.0));

    const SimdScalar a = scalarSet(static_cast<Real>(6.0));
    const SimdScalar b = scalarSet(static_cast<Real>(2.0));
    const SimdScalar c = scalarSet(static_cast<Real>(5.0));

    EXPECT_NEAR(scalarCast(scalarAdd(a, b)), static_cast<Real>(8.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarSub(a, b)), static_cast<Real>(4.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarMul(a, b)), static_cast<Real>(12.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarDiv(a, b)), static_cast<Real>(3.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarNeg(a)), static_cast<Real>(-6.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarAbs(scalarNeg(a))), static_cast<Real>(6.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarMulAdd(a, b, c)), static_cast<Real>(17.0), static_cast<Real>(1.0e-6));
    EXPECT_NEAR(scalarCast(scalarNegMulSub(a, b, c)), static_cast<Real>(-7.0), static_cast<Real>(1.0e-6));

    EXPECT_NEAR(
        scalarCast(scalarSqrt(scalarSet(static_cast<Real>(9.0)))), static_cast<Real>(3.0), static_cast<Real>(1.0e-6)
    );
    EXPECT_NEAR(
        scalarCast(scalarSqrtReciprocal(scalarSet(static_cast<Real>(4.0)))),
        static_cast<Real>(0.5),
        static_cast<Real>(1.0e-6)
    );
    EXPECT_NEAR(
        scalarCast(scalarReciprocal(scalarSet(static_cast<Real>(4.0)))),
        static_cast<Real>(0.25),
        static_cast<Real>(1.0e-6)
    );
}

TYPED_TEST(ScalarTypedTest, MinMaxClampSelectLerpAndComparisons)
{
    using Real = TypeParam;
    using SimdScalar = typename SimdTraits<Real>::Scalar;

    const SimdScalar lo = scalarSet(static_cast<Real>(-2.0));
    const SimdScalar hi = scalarSet(static_cast<Real>(5.0));
    const SimdScalar mid = scalarSet(static_cast<Real>(2.0));

    EXPECT_NEAR(scalarCast(scalarMin(lo, hi)), static_cast<Real>(-2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarCast(scalarMax(lo, hi)), static_cast<Real>(5.0), static_cast<Real>(0.0));
    EXPECT_NEAR(
        scalarCast(scalarClamp(scalarSet(static_cast<Real>(-10.0)), lo, hi)),
        static_cast<Real>(-2.0),
        static_cast<Real>(0.0)
    );
    EXPECT_NEAR(
        scalarCast(scalarClamp(scalarSet(static_cast<Real>(10.0)), lo, hi)),
        static_cast<Real>(5.0),
        static_cast<Real>(0.0)
    );
    EXPECT_NEAR(scalarCast(scalarClamp(mid, lo, hi)), static_cast<Real>(2.0), static_cast<Real>(0.0));

    EXPECT_NEAR(scalarCast(scalarSelect(true, lo, hi)), static_cast<Real>(-2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarCast(scalarSelect(false, lo, hi)), static_cast<Real>(5.0), static_cast<Real>(0.0));

    EXPECT_NEAR(
        scalarCast(scalarLerp(lo, hi, scalarSet(static_cast<Real>(0.0)))),
        static_cast<Real>(-2.0),
        static_cast<Real>(0.0)
    );
    EXPECT_NEAR(
        scalarCast(scalarLerp(lo, hi, scalarSet(static_cast<Real>(1.0)))),
        static_cast<Real>(5.0),
        static_cast<Real>(0.0)
    );
    EXPECT_NEAR(
        scalarCast(scalarLerp(lo, hi, scalarSet(static_cast<Real>(0.5)))),
        static_cast<Real>(1.5),
        static_cast<Real>(1.0e-6)
    );

    EXPECT_TRUE(scalarEqual(mid, scalarSet(static_cast<Real>(2.0))));
    EXPECT_FALSE(scalarEqual(lo, hi));
    EXPECT_TRUE(scalarLessThan(lo, hi));
    EXPECT_TRUE(scalarLessEqual(lo, lo));
    EXPECT_TRUE(scalarGreaterThan(hi, lo));
    EXPECT_TRUE(scalarGreaterEqual(hi, hi));
    EXPECT_TRUE(scalarNearEqual(mid, scalarSet(static_cast<Real>(2.000001)), scalarSet(static_cast<Real>(1.0e-4))));
    EXPECT_FALSE(scalarNearEqual(lo, hi, scalarSet(static_cast<Real>(1.0e-4))));

    EXPECT_TRUE(scalarIsFinite(mid));
    EXPECT_FALSE(scalarIsFinite(scalarSet(gp::NumericLimits<Real>::infinity())));
    EXPECT_FALSE(scalarIsFinite(scalarSet(-gp::NumericLimits<Real>::infinity())));
    EXPECT_FALSE(scalarIsFinite(scalarSet(gp::NumericLimits<Real>::quietNaN())));
}

TYPED_TEST(ScalarTypedTest, FloorCeilAndRoundingEdgeCases)
{
    using Real = TypeParam;
    using Tol = ScalarTestTolerance<Real>;

    EXPECT_NEAR(scalarFloor(static_cast<Real>(1.8)), static_cast<Real>(1.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarFloor(static_cast<Real>(-1.8)), static_cast<Real>(-2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarCeil(static_cast<Real>(1.8)), static_cast<Real>(2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarCeil(static_cast<Real>(-1.8)), static_cast<Real>(-1.0), static_cast<Real>(0.0));

    // Symmetric rounding (ties away from zero)
    EXPECT_NEAR(scalarRoundSymmetric(static_cast<Real>(1.5)), static_cast<Real>(2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundSymmetric(static_cast<Real>(2.5)), static_cast<Real>(3.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundSymmetric(static_cast<Real>(-1.5)), static_cast<Real>(-2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundSymmetric(static_cast<Real>(-2.5)), static_cast<Real>(-3.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundSymmetric(static_cast<Real>(1.2)), static_cast<Real>(1.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundSymmetric(static_cast<Real>(-1.2)), static_cast<Real>(-1.0), static_cast<Real>(0.0));

    // Banker's rounding (ties to even)
    EXPECT_NEAR(scalarRoundBankers(static_cast<Real>(1.5)), static_cast<Real>(2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundBankers(static_cast<Real>(2.5)), static_cast<Real>(2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundBankers(static_cast<Real>(-1.5)), static_cast<Real>(-2.0), static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundBankers(static_cast<Real>(-2.5)), static_cast<Real>(-2.0), static_cast<Real>(0.0));

    // Large values without fractional parts remain unchanged
    const Real largeVal = Tol::kLargeNoFrac + static_cast<Real>(1.0);
    EXPECT_NEAR(scalarFloor(largeVal), largeVal, static_cast<Real>(0.0));
    EXPECT_NEAR(scalarCeil(largeVal), largeVal, static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundSymmetric(largeVal), largeVal, static_cast<Real>(0.0));
    EXPECT_NEAR(scalarRoundBankers(largeVal), largeVal, static_cast<Real>(0.0));

    // NaN passes through unchanged
    const Real qNaN = gp::NumericLimits<Real>::quietNaN();
    EXPECT_TRUE(gp::math::isNaN(scalarFloor(qNaN)));
    EXPECT_TRUE(gp::math::isNaN(scalarCeil(qNaN)));
    EXPECT_TRUE(gp::math::isNaN(scalarRoundSymmetric(qNaN)));
    EXPECT_TRUE(gp::math::isNaN(scalarRoundBankers(qNaN)));

    // Fraction
    EXPECT_NEAR(scalarFraction(static_cast<Real>(3.25)), static_cast<Real>(0.25), static_cast<Real>(1.0e-6));
}

TYPED_TEST(ScalarTypedTest, ExpLogPowAndEerp)
{
    using Real = TypeParam;
    using Tol = ScalarTestTolerance<Real>;

    const Real expInputs[] = { static_cast<Real>(-4.0), static_cast<Real>(-1.0), static_cast<Real>(0.0),
                               static_cast<Real>(0.5),  static_cast<Real>(1.0),  static_cast<Real>(3.25) };
    for (const Real x: expInputs)
    {
        const Real expected = std::exp(x);
        const Real actual = scalarExp(x);
        EXPECT_NEAR(actual, expected, expected * Tol::kExpLogTol + Tol::kExpLogTol);
    }

    const Real logInputs[] = { static_cast<Real>(0.125), static_cast<Real>(0.5),
                               static_cast<Real>(1.0),   static_cast<Real>(2.718281828459045),
                               static_cast<Real>(10.0),  static_cast<Real>(1000.0) };
    for (const Real x: logInputs)
    {
        const Real expected = std::log(x);
        const Real actual = scalarLog(x);
        EXPECT_NEAR(actual, expected, gp::math::abs(expected) * Tol::kExpLogTol + Tol::kExpLogTol);
    }

    // Special values
    EXPECT_TRUE(std::isinf(scalarLog(static_cast<Real>(0.0))));
    EXPECT_LT(scalarLog(static_cast<Real>(0.0)), static_cast<Real>(0.0));
    EXPECT_TRUE(gp::math::isNaN(scalarLog(static_cast<Real>(-1.0))));
    EXPECT_TRUE(gp::math::isNaN(scalarExp(gp::NumericLimits<Real>::quietNaN())));

    // Pow & Eerp
    EXPECT_NEAR(
        scalarPow(static_cast<Real>(2.0), static_cast<Real>(3.0)),
        static_cast<Real>(8.0),
        static_cast<Real>(8.0) * Tol::kExpLogTol
    );
    EXPECT_NEAR(
        scalarEerp(static_cast<Real>(2.0), static_cast<Real>(8.0), static_cast<Real>(0.5)),
        static_cast<Real>(4.0),
        static_cast<Real>(4.0) * Tol::kExpLogTol
    );
}

TYPED_TEST(ScalarTypedTest, TrigonometryAndAngleConversions)
{
    using Real = TypeParam;
    using Tol = ScalarTestTolerance<Real>;

    const Real angles[] = { static_cast<Real>(-4.5),
                            static_cast<Real>(-constants::kPi<Real>),
                            static_cast<Real>(-constants::kHalfPi<Real>),
                            static_cast<Real>(-0.5),
                            static_cast<Real>(0.0),
                            static_cast<Real>(0.5),
                            static_cast<Real>(constants::kHalfPi<Real>),
                            static_cast<Real>(constants::kPi<Real>),
                            static_cast<Real>(5.25) };

    for (const Real angle: angles)
    {
        EXPECT_NEAR(scalarSin(angle), std::sin(angle), Tol::kTrigTol);
        EXPECT_NEAR(scalarCos(angle), std::cos(angle), Tol::kTrigTol);

        Real outSin = static_cast<Real>(0.0);
        Real outCos = static_cast<Real>(0.0);
        scalarSinCos(angle, outSin, outCos);
        EXPECT_NEAR(outSin, std::sin(angle), Tol::kTrigTol);
        EXPECT_NEAR(outCos, std::cos(angle), Tol::kTrigTol);
    }

    EXPECT_NEAR(
        scalarTan(static_cast<Real>(0.7)), std::tan(static_cast<Real>(0.7)), Tol::kTrigTol * static_cast<Real>(4.0)
    );

    const Real unitValues[] = { static_cast<Real>(-1.0), static_cast<Real>(-0.75), static_cast<Real>(-0.25),
                                static_cast<Real>(0.0),  static_cast<Real>(0.25),  static_cast<Real>(0.75),
                                static_cast<Real>(1.0) };
    for (const Real v: unitValues)
    {
        EXPECT_NEAR(scalarAsin(v), std::asin(v), Tol::kTrigTol);
        EXPECT_NEAR(scalarAcos(v), std::acos(v), Tol::kTrigTol);
    }

    const Real atanValues[] = { static_cast<Real>(-10.0), static_cast<Real>(-1.0), static_cast<Real>(-0.3),
                                static_cast<Real>(0.0),   static_cast<Real>(0.3),  static_cast<Real>(1.0),
                                static_cast<Real>(10.0) };
    for (const Real v: atanValues)
    {
        EXPECT_NEAR(scalarAtan(v), std::atan(v), Tol::kTrigTol);
    }

    // All 4 quadrants + axes for atan2
    EXPECT_NEAR(
        scalarAtan2(static_cast<Real>(1.0), static_cast<Real>(1.0)),
        std::atan2(static_cast<Real>(1.0), static_cast<Real>(1.0)),
        Tol::kTrigTol
    );
    EXPECT_NEAR(
        scalarAtan2(static_cast<Real>(1.0), static_cast<Real>(-1.0)),
        std::atan2(static_cast<Real>(1.0), static_cast<Real>(-1.0)),
        Tol::kTrigTol
    );
    EXPECT_NEAR(
        scalarAtan2(static_cast<Real>(-1.0), static_cast<Real>(-1.0)),
        std::atan2(static_cast<Real>(-1.0), static_cast<Real>(-1.0)),
        Tol::kTrigTol
    );
    EXPECT_NEAR(
        scalarAtan2(static_cast<Real>(-1.0), static_cast<Real>(1.0)),
        std::atan2(static_cast<Real>(-1.0), static_cast<Real>(1.0)),
        Tol::kTrigTol
    );
    EXPECT_NEAR(scalarAtan2(static_cast<Real>(1.0), static_cast<Real>(0.0)), constants::kHalfPi<Real>, Tol::kTrigTol);
    EXPECT_NEAR(scalarAtan2(static_cast<Real>(-1.0), static_cast<Real>(0.0)), -constants::kHalfPi<Real>, Tol::kTrigTol);
    EXPECT_NEAR(scalarAtan2(static_cast<Real>(0.0), static_cast<Real>(0.0)), static_cast<Real>(0.0), Tol::kTrigTol);

    // Degree / Radian conversions
    EXPECT_NEAR(scalarDegToRad(static_cast<Real>(180.0)), constants::kPi<Real>, Tol::kTrigTol);
    EXPECT_NEAR(
        scalarRadToDeg(constants::kPi<Real>), static_cast<Real>(180.0), Tol::kTrigTol * static_cast<Real>(100.0)
    );
}

}   // namespace gp::simd::tests
