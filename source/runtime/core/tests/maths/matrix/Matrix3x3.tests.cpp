// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix3x3.hpp"
#include "maths/base/Constants.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix3x3TypedTest : public ::testing::Test
{};

using Matrix3x3ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix3x3TypedTest, Matrix3x3ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix3x3<gp::Float64> kConstM3{ 2.0, 1.0, 0.0, -1.0, 3.0, 2.0, 0.5, -2.0, 4.0 };
static_assert(kConstM3.trace() == 9.0);
static_assert(kConstM3.transposed().m01 == -1.0);
static_assert((kConstM3 * kConstM3.inversed()).isIdentity(1.0e-12));

}   // namespace

TYPED_TEST(Matrix3x3TypedTest, AlgebraInverseCofactorAndSimdBridge)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-4f) : T(1.0e-11);

    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    const Matrix3x3<T> b{ T(1.0), T(-1.0), T(2.0), T(0.0), T(2.0), T(1.0), T(3.0), T(0.5), T(-1.0) };

    EXPECT_TRUE(a.isFinite());
    EXPECT_NEAR((a * b).determinant(), a.determinant() * b.determinant(), kEps * T(10.0));

    const Matrix3x3<T> aInv = a.inversed();
    EXPECT_TRUE((a * aInv).isIdentity(kEps));
    EXPECT_TRUE((aInv * a).isIdentity(kEps));

    // A * adj(A) == det(A) * I
    EXPECT_TRUE((a * a.adjugate()).isNearlyEqual(Matrix3x3<T>{ a.determinant() }, kEps * T(10.0)));

    // Singular fallback
    const Matrix3x3<T> singular{ T(1.0), T(2.0), T(3.0), T(2.0), T(4.0), T(6.0), T(0.0), T(0.0), T(1.0) };
    Matrix3x3<T> outInv{};
    EXPECT_FALSE(singular.tryInverse(outInv));
    EXPECT_TRUE(singular.inversed().isIdentity(kEps));

    // SIMD bridge
    EXPECT_TRUE(Matrix3x3<T>::fromSimd(a.toSimd()).isNearlyEqual(a, kEps));
}

TYPED_TEST(Matrix3x3TypedTest, RotationsAndVectorTransform)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-4f) : T(1.0e-11);

    // +90 deg around +Z maps +X -> +Y
    const Matrix3x3<T> rz = Matrix3x3<T>::rotationZ(Constants<T>::halfPi);
    const Vector3<T> rVec = rz * Vector3<T>{ T(1.0), T(0.0), T(0.0) };
    EXPECT_NEAR(rVec.x, T(0.0), kEps);
    EXPECT_NEAR(rVec.y, T(1.0), kEps);
    EXPECT_NEAR(rVec.z, T(0.0), kEps);

    // Axis-angle matches rotationZ and quaternion conversion
    const Matrix3x3<T> rAxis = Matrix3x3<T>::rotationAxis(Vector3<T>{ T(0.0), T(0.0), T(1.0) }, Constants<T>::halfPi);
    const T s = std::sin(Constants<T>::halfPi * T(0.5));
    const T c = std::cos(Constants<T>::halfPi * T(0.5));
    const Matrix3x3<T> rQuat = Matrix3x3<T>::fromQuaternion(T(0.0), T(0.0), s, c);
    EXPECT_TRUE(rAxis.isNearlyEqual(rz, kEps));
    EXPECT_TRUE(rQuat.isNearlyEqual(rz, kEps));

    // Orthogonal rotation: R^-1 == R^T
    const Matrix3x3<T> rArb = Matrix3x3<T>::rotationAxis(Vector3<T>{ T(1.0), T(2.0), T(3.0) }.getSafeNormal(), T(1.1));
    EXPECT_TRUE(rArb.inversed().isNearlyEqual(rArb.transposed(), kEps));
}

}   // namespace gp::math::tests
