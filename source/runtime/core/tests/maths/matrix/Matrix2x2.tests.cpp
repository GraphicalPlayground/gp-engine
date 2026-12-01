// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix2x2.hpp"
#include "maths/base/Constants.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix2x2TypedTest : public ::testing::Test
{};

using Matrix2x2ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix2x2TypedTest, Matrix2x2ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix2x2<gp::Float64> kConstA{ 1.0, 2.0, 3.0, 4.0 };
constexpr Matrix2x2<gp::Float64> kConstB{ 2.0, -1.0, 0.5, 3.0 };
constexpr Matrix2x2<gp::Float64> kConstProd = kConstA * kConstB;
static_assert(kConstA.determinant() == -2.0);
static_assert(kConstA.trace() == 5.0);
static_assert(kConstA.transposed().m01 == 3.0);
static_assert(kConstProd.m00 == 3.0 && kConstProd.m01 == 5.0);
static_assert((kConstA * kConstA.inversed()).isIdentity(1.0e-12));

}   // namespace

TYPED_TEST(Matrix2x2TypedTest, ConstructionAccessorsAndOperators)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-5f) : T(1.0e-12);

    const Matrix2x2<T> id = Matrix2x2<T>::identity();
    EXPECT_TRUE(id.isIdentity(kEps));
    EXPECT_TRUE(id.isFinite());
    EXPECT_NEAR(id.trace(), T(2.0), kEps);
    EXPECT_NEAR(id.determinant(), T(1.0), kEps);

    Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    EXPECT_NEAR(m(0, 1), T(2.0), kEps);
    EXPECT_NEAR(m(1, 0), T(3.0), kEps);
    // clang-format off
    EXPECT_EQ(m.getRow(0), (Vector2<T>{ T(1.0), T(2.0) }));
    EXPECT_EQ(m.getColumn(1), (Vector2<T>{ T(2.0), T(4.0) }));
    // clang-format on

    m.setRow(1, Vector2<T>{ T(5.0), T(6.0) });
    EXPECT_NEAR(m.m10, T(5.0), kEps);
    EXPECT_NEAR(m.m11, T(6.0), kEps);

    // Arithmetic operators
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> b{ T(5.0), T(6.0), T(7.0), T(8.0) };
    EXPECT_TRUE(((a + b) - b).isNearlyEqual(a, kEps));
    EXPECT_TRUE((T(2.0) * a).isNearlyEqual(a * T(2.0), kEps));
    EXPECT_TRUE(((a * T(4.0)) / T(4.0)).isNearlyEqual(a, kEps));
    EXPECT_TRUE((a + (-a)).isNearlyEqual(Matrix2x2<T>::zero(), kEps));
}

TYPED_TEST(Matrix2x2TypedTest, LinearAlgebraTransformsAndSimdBridge)
{
    using T = TypeParam;
    constexpr T kEps = std::is_same_v<T, gp::Float32> ? T(1.0e-4f) : T(1.0e-11);

    const Matrix2x2<T> a{ T(2.0), T(1.0), T(5.0), T(3.0) };
    const Matrix2x2<T> aInv = a.inversed();
    EXPECT_TRUE((a * aInv).isIdentity(kEps));
    EXPECT_TRUE((aInv * a).isIdentity(kEps));

    Matrix2x2<T> outInv{};
    EXPECT_TRUE(a.tryInverse(outInv));
    EXPECT_TRUE(outInv.isNearlyEqual(aInv, kEps));

    const Matrix2x2<T> singular{ T(1.0), T(2.0), T(2.0), T(4.0) };
    EXPECT_FALSE(singular.tryInverse(outInv));
    EXPECT_TRUE(singular.inversed().isIdentity(kEps));

    // 90-degree CCW rotation maps (1, 0) -> (0, 1)
    const Matrix2x2<T> rot90 = Matrix2x2<T>::rotation(Constants<T>::halfPi);
    const Vector2<T> vRot = rot90 * Vector2<T>{ T(1.0), T(0.0) };
    EXPECT_NEAR(vRot.x, T(0.0), kEps);
    EXPECT_NEAR(vRot.y, T(1.0), kEps);

    // Scale & shear
    const Vector2<T> vScaled = Matrix2x2<T>::scale(T(2.0), T(3.0)) * Vector2<T>{ T(4.0), T(5.0) };
    EXPECT_NEAR(vScaled.x, T(8.0), kEps);
    EXPECT_NEAR(vScaled.y, T(15.0), kEps);

    // SIMD round-trip
    const Matrix2x2<T> roundTrip = Matrix2x2<T>::fromSimd(a.toSimd());
    EXPECT_TRUE(roundTrip.isNearlyEqual(a, kEps));
}

}   // namespace gp::math::tests
