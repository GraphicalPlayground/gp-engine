// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/vector/Vector3Simd.hpp"
#include <gtest/gtest.h>
#include <limits>

namespace gp::tests
{

using Vector3SimdScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;

template <typename T>
class Vector3SimdTypedTest : public ::testing::Test
{};

TYPED_TEST_SUITE(Vector3SimdTypedTest, Vector3SimdScalarTypes);

TYPED_TEST(Vector3SimdTypedTest, PackedInteropAndConstexprParity)
{
    using Scalar = TypeParam;
    using Vec = gp::math::Vector3<Scalar>;
    using VecSimd = gp::math::Vector3Simd<Scalar>;

    constexpr Vec a{ Scalar{ 1 }, Scalar{ 2 }, Scalar{ 3 } };
    constexpr Vec b{ Scalar{ 4 }, Scalar{ -5 }, Scalar{ 6 } };
    constexpr Vec cCross = a ^ b;
    constexpr Scalar cDot = a | b;
    constexpr Vec cAdd = a + b;

    const Vec rCross = a ^ b;
    const Scalar rDot = a | b;
    const Vec rAdd = a + b;

    EXPECT_TRUE(rCross.equals(cCross, Scalar{ 1e-5 }));
    EXPECT_NEAR(rDot, cDot, Scalar{ 1e-5 });
    EXPECT_TRUE(rAdd.equals(cAdd, Scalar{ 1e-5 }));

    const VecSimd sa{ a };
    const Vec roundTrip = Vec::fromSimd(a.toSimd());
    EXPECT_TRUE(roundTrip.equals(a, Scalar{ 1e-6 }));
    EXPECT_TRUE(sa.toVector().equals(a, Scalar{ 1e-6 }));
    EXPECT_NEAR(sa.x(), Scalar{ 1 }, Scalar{ 1e-6 });
    EXPECT_NEAR(sa.y(), Scalar{ 2 }, Scalar{ 1e-6 });
    EXPECT_NEAR(sa.z(), Scalar{ 3 }, Scalar{ 1e-6 });
}

TYPED_TEST(Vector3SimdTypedTest, ArithmeticGeometryAndUtilities)
{
    using Scalar = TypeParam;
    using VecSimd = gp::math::Vector3Simd<Scalar>;

    const VecSimd ux{ Scalar{ 1 }, Scalar{ 0 }, Scalar{ 0 } };
    const VecSimd uy{ Scalar{ 0 }, Scalar{ 1 }, Scalar{ 0 } };
    const VecSimd uz = ux.cross(uy);
    EXPECT_TRUE(uz.isNearlyEqual(VecSimd{ Scalar{ 0 }, Scalar{ 0 }, Scalar{ 1 } }, Scalar{ 1e-5 }));

    const VecSimd a{ Scalar{ 2 }, Scalar{ 3 }, Scalar{ 6 } };
    EXPECT_NEAR(a.lengthSquared(), Scalar{ 49 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.length(), Scalar{ 7 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.distanceTo(VecSimd::zero()), Scalar{ 7 }, Scalar{ 1e-5 });

    const VecSimd n = a.safeNormalized();
    EXPECT_TRUE(n.isNormalized(Scalar{ 1e-4 }));
    EXPECT_NEAR(n.length(), Scalar{ 1 }, Scalar{ 1e-5 });

    const VecSimd zeroNorm = VecSimd::zero().safeNormalized(ux);
    EXPECT_TRUE(zeroNorm.isNearlyEqual(ux, Scalar{ 1e-5 }));

    VecSimd acc = a;
    acc += VecSimd::one();
    acc -= VecSimd::one();
    acc *= Scalar{ 2 };
    acc /= Scalar{ 2 };
    EXPECT_TRUE(acc.isNearlyEqual(a, Scalar{ 1e-5 }));

    const VecSimd clamped =
        VecSimd::clamp(VecSimd{ Scalar{ -2 }, Scalar{ 0.5 }, Scalar{ 9 } }, VecSimd::zero(), VecSimd::one());
    EXPECT_TRUE(clamped.isNearlyEqual(VecSimd{ Scalar{ 0 }, Scalar{ 0.5 }, Scalar{ 1 } }, Scalar{ 1e-5 }));

    const VecSimd lerped = VecSimd::lerp(VecSimd::zero(), a, Scalar{ 0.5 });
    EXPECT_TRUE(lerped.isNearlyEqual(VecSimd{ Scalar{ 1 }, Scalar{ 1.5 }, Scalar{ 3 } }, Scalar{ 1e-5 }));

    EXPECT_TRUE(a.isFinite());
    const VecSimd bad{ Scalar{ 1 }, std::numeric_limits<Scalar>::infinity(), Scalar{ 2 } };
    EXPECT_FALSE(bad.isFinite());
}

}   // namespace gp::tests
