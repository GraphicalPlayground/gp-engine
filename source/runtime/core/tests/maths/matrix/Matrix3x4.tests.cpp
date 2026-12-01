// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix3x4.hpp"
#include "maths/base/Constants.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix3x4TypedTest : public ::testing::Test
{};

using Matrix3x4ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix3x4TypedTest, Matrix3x4ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix3x4<gp::Float64> kConstT = Matrix3x4<gp::Float64>::translation(10.0, -5.0, 3.0);
constexpr Matrix3x4<gp::Float64> kConstS = Matrix3x4<gp::Float64>::scale(2.0, 3.0, 4.0);
constexpr Matrix3x4<gp::Float64> kConstTS = kConstT * kConstS;
static_assert(kConstTS.determinant() == 24.0);
static_assert((kConstTS * kConstTS.inversed()).isIdentity(1.0e-12));

}   // namespace

TYPED_TEST(Matrix3x4TypedTest, AffineCompositionInverseAndPointDirectionTransform)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-4f) : T(1.0e-10);

    const Vector3<T> axis = Vector3<T>{ T(0.0), T(1.0), T(1.0) }.getSafeNormal();
    const Vector3<T> trans{ T(10.0), T(-4.0), T(7.5) };
    const Vector3<T> scaleVec{ T(2.0), T(0.5), T(3.0) };

    const Matrix3x4<T> m = Matrix3x4<T>::trs(trans, axis, T(0.9), scaleVec);
    EXPECT_TRUE(m.isFinite());
    EXPECT_EQ(m.getTranslation(), trans);

    const Matrix3x4<T> mInv = m.inversed();
    EXPECT_TRUE((m * mInv).isIdentity(kEps));
    EXPECT_TRUE((mInv * m).isIdentity(kEps));

    // Point transform round-trip
    const Vector3<T> pt{ T(1.5), T(-2.0), T(4.0) };
    const Vector3<T> worldPt = m.transformPoint(pt);
    const Vector3<T> localPt = mInv.transformPoint(worldPt);
    EXPECT_NEAR(localPt.x, pt.x, kEps);
    EXPECT_NEAR(localPt.y, pt.y, kEps);
    EXPECT_NEAR(localPt.z, pt.z, kEps);

    // Direction ignores translation
    const Vector3<T> dir{ T(1.0), T(0.0), T(0.0) };
    const Vector3<T> worldDir = m.transformDirection(dir);
    const Vector3<T> expectedPoint = worldDir + trans;
    const Vector3<T> actualPoint = m.transformPoint(dir);
    EXPECT_NEAR(actualPoint.x, expectedPoint.x, kEps);
    EXPECT_NEAR(actualPoint.y, expectedPoint.y, kEps);
    EXPECT_NEAR(actualPoint.z, expectedPoint.z, kEps);

    // Matrix3x4 * Vector4
    const Vector3<T> viaVec4 = m * Vector4<T>{ pt.x, pt.y, pt.z, T(1.0) };
    EXPECT_NEAR(viaVec4.x, worldPt.x, kEps);
    EXPECT_NEAR(viaVec4.y, worldPt.y, kEps);
    EXPECT_NEAR(viaVec4.z, worldPt.z, kEps);

    // SIMD bridge round-trip
    EXPECT_TRUE(Matrix3x4<T>::fromSimd(m.toSimd()).isNearlyEqual(m, kEps));
}

}   // namespace gp::math::tests
