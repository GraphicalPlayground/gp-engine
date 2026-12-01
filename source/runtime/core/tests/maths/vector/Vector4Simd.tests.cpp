// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/vector/Vector4Simd.hpp"
#include <gtest/gtest.h>
#include <limits>

namespace gp::tests
{

using Vector4SimdScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;

template <typename T>
class Vector4SimdTypedTest : public ::testing::Test
{};

TYPED_TEST_SUITE(Vector4SimdTypedTest, Vector4SimdScalarTypes);

TYPED_TEST(Vector4SimdTypedTest, PackedInteropAndConstexprParity)
{
    using Scalar = TypeParam;
    using Vec = gp::math::Vector4<Scalar>;
    using VecSimd = gp::math::Vector4Simd<Scalar>;

    constexpr Vec a{ Scalar{ 1 }, Scalar{ 2 }, Scalar{ 3 }, Scalar{ 4 } };
    constexpr Vec b{ Scalar{ 2 }, Scalar{ -1 }, Scalar{ 5 }, Scalar{ -2 } };
    constexpr Vec cCross = a ^ b;
    constexpr Scalar cDot = a | b;
    constexpr Vec cAdd = a + b;
    constexpr Vec cDiv = a / b;

    const Vec rCross = a ^ b;
    const Scalar rDot = a | b;
    const Vec rAdd = a + b;
    const Vec rDiv = a / b;

    EXPECT_TRUE(rCross.equals(cCross, Scalar{ 1e-5 }));
    EXPECT_NEAR(rDot, cDot, Scalar{ 1e-5 });
    EXPECT_TRUE(rAdd.equals(cAdd, Scalar{ 1e-5 }));
    EXPECT_TRUE(rDiv.equals(cDiv, Scalar{ 1e-5 }));

    const VecSimd sa{ a };
    const Vec roundTrip = Vec::fromSimd(a.toSimd());
    EXPECT_TRUE(roundTrip.equals(a, Scalar{ 1e-6 }));
    EXPECT_TRUE(sa.toVector().equals(a, Scalar{ 1e-6 }));
    EXPECT_NEAR(sa.x(), Scalar{ 1 }, Scalar{ 1e-6 });
    EXPECT_NEAR(sa.y(), Scalar{ 2 }, Scalar{ 1e-6 });
    EXPECT_NEAR(sa.z(), Scalar{ 3 }, Scalar{ 1e-6 });
    EXPECT_NEAR(sa.w(), Scalar{ 4 }, Scalar{ 1e-6 });
}

TYPED_TEST(Vector4SimdTypedTest, ArithmeticGeometryAndUtilities)
{
    using Scalar = TypeParam;
    using VecSimd = gp::math::Vector4Simd<Scalar>;

    const VecSimd a{ Scalar{ 1 }, Scalar{ 2 }, Scalar{ 2 }, Scalar{ 4 } };
    const VecSimd b{ Scalar{ 2 }, Scalar{ 4 }, Scalar{ 2 }, Scalar{ 8 } };

    EXPECT_NEAR(a.lengthSquared(), Scalar{ 25 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.length(), Scalar{ 5 }, Scalar{ 1e-5 });
    EXPECT_NEAR(a.dot(b), Scalar{ 46 }, Scalar{ 1e-5 });

    const VecSimd n = a.safeNormalized();
    EXPECT_TRUE(n.isNormalized(Scalar{ 1e-4 }));
    EXPECT_NEAR(n.length(), Scalar{ 1 }, Scalar{ 1e-5 });

    const VecSimd cross = VecSimd{ Scalar{ 1 }, Scalar{ 0 }, Scalar{ 0 }, Scalar{ 9 } }.cross3(
        VecSimd{ Scalar{ 0 }, Scalar{ 1 }, Scalar{ 0 }, Scalar{ 7 } }
    );
    EXPECT_TRUE(cross.isNearlyEqual(VecSimd{ Scalar{ 0 }, Scalar{ 0 }, Scalar{ 1 }, Scalar{ 0 } }, Scalar{ 1e-5 }));

    const VecSimd recip = b.reciprocal();
    EXPECT_TRUE((b * recip).isNearlyEqual(VecSimd::one(), Scalar{ 1e-5 }));

    const VecSimd quotient = b / a;
    EXPECT_TRUE(quotient.isNearlyEqual(VecSimd{ Scalar{ 2 }, Scalar{ 2 }, Scalar{ 1 }, Scalar{ 2 } }, Scalar{ 1e-5 }));

    const VecSimd fma = VecSimd::mulAdd(a, VecSimd{ Scalar{ 2 } }, VecSimd::one());
    EXPECT_TRUE(fma.isNearlyEqual(VecSimd{ Scalar{ 3 }, Scalar{ 5 }, Scalar{ 5 }, Scalar{ 9 } }, Scalar{ 1e-5 }));

    const VecSimd clamped = VecSimd::clamp(
        VecSimd{ Scalar{ -1 }, Scalar{ 0.5 }, Scalar{ 2 }, Scalar{ 0 } }, VecSimd::zero(), VecSimd::one()
    );
    EXPECT_TRUE(clamped.isNearlyEqual(VecSimd{ Scalar{ 0 }, Scalar{ 0.5 }, Scalar{ 1 }, Scalar{ 0 } }, Scalar{ 1e-5 }));

    EXPECT_TRUE(a.isFinite());
    const VecSimd bad{ Scalar{ 1 }, Scalar{ 2 }, Scalar{ 3 }, std::numeric_limits<Scalar>::quiet_NaN() };
    EXPECT_FALSE(bad.isFinite());
}

}   // namespace gp::tests
