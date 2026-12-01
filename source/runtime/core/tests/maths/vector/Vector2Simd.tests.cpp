// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/vector/Vector2Simd.hpp"
#include <gtest/gtest.h>
#include <limits>

namespace gp::tests
{

using Vector2SimdScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;

template <typename T>
class Vector2SimdTypedTest : public ::testing::Test
{};

TYPED_TEST_SUITE(Vector2SimdTypedTest, Vector2SimdScalarTypes);

TYPED_TEST(Vector2SimdTypedTest, PackedInteropAndConstexprParity)
{
    using Scalar = TypeParam;
    using Vec = gp::math::Vector2<Scalar>;
    using VecSimd = gp::math::Vector2Simd<Scalar>;

    constexpr Vec a{ Scalar{ 3 }, Scalar{ 4 } };
    constexpr Vec b{ Scalar{ -2 }, Scalar{ 5 } };
    constexpr Vec cAdd = a + b;
    constexpr Vec cSub = a - b;
    constexpr Vec cMul = a * b;
    constexpr Scalar cDot = a | b;

    const Vec rAdd = a + b;
    const Vec rSub = a - b;
    const Vec rMul = a * b;
    const Scalar rDot = a | b;

    EXPECT_TRUE(rAdd.equals(cAdd, Scalar{ 1e-5 }));
    EXPECT_TRUE(rSub.equals(cSub, Scalar{ 1e-5 }));
    EXPECT_TRUE(rMul.equals(cMul, Scalar{ 1e-5 }));
    EXPECT_NEAR(rDot, cDot, Scalar{ 1e-5 });

    const VecSimd sa{ a };
    const Vec roundTrip = Vec::fromSimd(a.toSimd());
    EXPECT_TRUE(roundTrip.equals(a, Scalar{ 1e-6 }));
    EXPECT_TRUE(sa.toVector().equals(a, Scalar{ 1e-6 }));
    EXPECT_NEAR(sa.x(), Scalar{ 3 }, Scalar{ 1e-6 });
    EXPECT_NEAR(sa.y(), Scalar{ 4 }, Scalar{ 1e-6 });
}

TYPED_TEST(Vector2SimdTypedTest, ArithmeticGeometryAndUtilities)
{
    using Scalar = TypeParam;
    using VecSimd = gp::math::Vector2Simd<Scalar>;

    const VecSimd a{ Scalar{ 3 }, Scalar{ 4 } };
    const VecSimd b{ Scalar{ 1 }, Scalar{ -2 } };

    EXPECT_NEAR(a.lengthSquared(), Scalar{ 25 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.length(), Scalar{ 5 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.dot(b), Scalar{ -5 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.cross(b), Scalar{ -10 }, Scalar{ 1e-5 });

    const VecSimd n = a.safeNormalized();
    EXPECT_NEAR(n.length(), Scalar{ 1 }, Scalar{ 1e-5 });
    EXPECT_NEAR(n.x(), Scalar{ 0.6 }, Scalar{ 1e-5 });
    EXPECT_NEAR(n.y(), Scalar{ 0.8 }, Scalar{ 1e-5 });

    const VecSimd zeroNorm = VecSimd::zero().safeNormalized(VecSimd::one());
    EXPECT_TRUE(zeroNorm.isNearlyEqual(VecSimd::one(), Scalar{ 1e-5 }));

    const VecSimd sum = a + b;
    const VecSimd diff = a - b;
    const VecSimd prod = a * b;
    const VecSimd scaled = (Scalar{ 2 } * a) / Scalar{ 2 };
    EXPECT_TRUE(sum.isNearlyEqual(VecSimd{ Scalar{ 4 }, Scalar{ 2 } }, Scalar{ 1e-5 }));
    EXPECT_TRUE(diff.isNearlyEqual(VecSimd{ Scalar{ 2 }, Scalar{ 6 } }, Scalar{ 1e-5 }));
    EXPECT_TRUE(prod.isNearlyEqual(VecSimd{ Scalar{ 3 }, Scalar{ -8 } }, Scalar{ 1e-5 }));
    EXPECT_TRUE(scaled.isNearlyEqual(a, Scalar{ 1e-5 }));
    EXPECT_TRUE((-a).isNearlyEqual(VecSimd{ Scalar{ -3 }, Scalar{ -4 } }, Scalar{ 1e-5 }));

    const VecSimd clamped = VecSimd::clamp(VecSimd{ Scalar{ -5 }, Scalar{ 10 } }, VecSimd::zero(), VecSimd::one());
    EXPECT_TRUE(clamped.isNearlyEqual(VecSimd{ Scalar{ 0 }, Scalar{ 1 } }, Scalar{ 1e-5 }));

    const VecSimd lerped = VecSimd::lerp(VecSimd::zero(), a, Scalar{ 0.5 });
    EXPECT_TRUE(lerped.isNearlyEqual(VecSimd{ Scalar{ 1.5 }, Scalar{ 2 } }, Scalar{ 1e-5 }));

    const VecSimd fma = VecSimd::mulAdd(a, b, VecSimd::one());
    EXPECT_TRUE(fma.isNearlyEqual(VecSimd{ Scalar{ 4 }, Scalar{ -7 } }, Scalar{ 1e-5 }));

    EXPECT_TRUE(a.isFinite());
    const VecSimd bad{ std::numeric_limits<Scalar>::quiet_NaN(), Scalar{ 1 } };
    EXPECT_FALSE(bad.isFinite());
}

}   // namespace gp::tests
