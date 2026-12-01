// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix4x4.hpp"
#include "maths/base/Constants.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix4x4TypedTest : public ::testing::Test
{};

using Matrix4x4ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix4x4TypedTest, Matrix4x4ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix4x4<gp::Float64> kConstM4{ 2.0, 1.0,  0.0, 0.5, -1.0, 3.0, 2.0,  -0.25,
                                           0.5, -2.0, 4.0, 1.0, 1.0,  2.0, -1.0, 3.0 };
static_assert(kConstM4.trace() == 12.0);
static_assert(kConstM4.transposed().m03 == 1.0);
static_assert((kConstM4 * kConstM4.inversed()).isIdentity(1.0e-11));

}   // namespace

TYPED_TEST(Matrix4x4TypedTest, GeneralAlgebraOperatorsAndSimdBridge)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-4f) : T(1.0e-10);

    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    const Matrix4x4<T> b{ T(1.0),  T(0.0), T(2.0), T(-1.0), T(0.5),  T(2.0),  T(-1.0), T(0.0),
                          T(-1.0), T(1.0), T(3.0), T(0.5),  T(0.25), T(-0.5), T(1.0),  T(2.0) };

    EXPECT_TRUE(a.isFinite());
    EXPECT_NEAR((a * b).determinant(), a.determinant() * b.determinant(), kEps * T(50.0));

    const Matrix4x4<T> aInv = a.inversed();
    EXPECT_TRUE((a * aInv).isIdentity(kEps));
    EXPECT_TRUE((aInv * a).isIdentity(kEps));

    // Associativity with column vector: (A * B) * v == A * (B * v)
    const Vector4<T> v{ T(1.0), T(-2.0), T(3.0), T(0.5) };
    const Vector4<T> lhs = (a * b) * v;
    const Vector4<T> rhs = a * (b * v);
    EXPECT_NEAR(lhs.x, rhs.x, kEps * T(10.0));
    EXPECT_NEAR(lhs.y, rhs.y, kEps * T(10.0));
    EXPECT_NEAR(lhs.z, rhs.z, kEps * T(10.0));
    EXPECT_NEAR(lhs.w, rhs.w, kEps * T(10.0));

    // Singular fallback
    const Matrix4x4<T> singular{ T(1.0), T(2.0), T(3.0), T(4.0), T(2.0), T(4.0), T(6.0), T(8.0),
                                 T(0.0), T(1.0), T(0.0), T(1.0), T(0.0), T(0.0), T(1.0), T(0.0) };
    Matrix4x4<T> outInv{};
    EXPECT_FALSE(singular.tryInverse(outInv));
    EXPECT_TRUE(singular.inversed().isIdentity(kEps));

    // SIMD bridge
    EXPECT_TRUE(Matrix4x4<T>::fromSimd(a.toSimd()).isNearlyEqual(a, kEps));
}

TYPED_TEST(Matrix4x4TypedTest, CameraViewAndProjectionMatrices)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-4f) : T(1.0e-10);

    const Vector3<T> eye{ T(0.0), T(2.0), T(-5.0) };
    const Vector3<T> target{ T(0.0), T(2.0), T(5.0) };
    const Vector3<T> up{ T(0.0), T(1.0), T(0.0) };

    const Matrix4x4<T> viewLH = Matrix4x4<T>::lookAtLH(eye, target, up);
    const Vector3<T> eyeView = viewLH.transformPoint(eye);
    const Vector3<T> targetView = viewLH.transformPoint(target);
    EXPECT_NEAR(eyeView.x, T(0.0), kEps);
    EXPECT_NEAR(eyeView.y, T(0.0), kEps);
    EXPECT_NEAR(eyeView.z, T(0.0), kEps);
    EXPECT_NEAR(targetView.z, T(10.0), kEps);

    // Perspective LH maps nearZ -> NDC 0, farZ -> NDC 1
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> perspLH = Matrix4x4<T>::perspectiveLH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ, farZ);
    const Vector3<T> nearNdc = perspLH.projectPoint(Vector3<T>{ T(0.0), T(0.0), nearZ });
    const Vector3<T> farNdc = perspLH.projectPoint(Vector3<T>{ T(0.0), T(0.0), farZ });
    EXPECT_NEAR(nearNdc.z, T(0.0), kEps);
    EXPECT_NEAR(farNdc.z, T(1.0), kEps);

    // Perspective RH maps -nearZ -> NDC 0, -farZ -> NDC 1
    const Matrix4x4<T> perspRH = Matrix4x4<T>::perspectiveRH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ, farZ);
    const Vector3<T> nearNdcRH = perspRH.projectPoint(Vector3<T>{ T(0.0), T(0.0), -nearZ });
    const Vector3<T> farNdcRH = perspRH.projectPoint(Vector3<T>{ T(0.0), T(0.0), -farZ });
    EXPECT_NEAR(nearNdcRH.z, T(0.0), kEps);
    EXPECT_NEAR(farNdcRH.z, T(1.0), kEps);

    // Orthographic LH maps nearZ -> 0, farZ -> 1
    const Matrix4x4<T> orthoLH = Matrix4x4<T>::orthographicLH(T(20.0), T(10.0), nearZ, farZ);
    const Vector3<T> orthoNear = orthoLH.transformPoint(Vector3<T>{ T(10.0), T(5.0), nearZ });
    const Vector3<T> orthoFar = orthoLH.transformPoint(Vector3<T>{ T(-10.0), T(-5.0), farZ });
    EXPECT_NEAR(orthoNear.x, T(1.0), kEps);
    EXPECT_NEAR(orthoNear.y, T(1.0), kEps);
    EXPECT_NEAR(orthoNear.z, T(0.0), kEps);
    EXPECT_NEAR(orthoFar.x, T(-1.0), kEps);
    EXPECT_NEAR(orthoFar.y, T(-1.0), kEps);
    EXPECT_NEAR(orthoFar.z, T(1.0), kEps);
}

}   // namespace gp::math::tests
