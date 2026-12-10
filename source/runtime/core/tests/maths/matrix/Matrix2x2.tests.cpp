// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix2x2.hpp"
#include "maths/base/Constants.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix2x2TypedTest : public ::testing::Test
{
protected:
    static constexpr InScalarType kEps =
        std::is_same_v<InScalarType, gp::Float32> ? InScalarType(1.0e-4f) : InScalarType(1.0e-11);
};

using Matrix2x2ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix2x2TypedTest, Matrix2x2ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix2x2<gp::Float64> kConstA{ 1.0, 2.0, 3.0, 4.0 };
constexpr Matrix2x2<gp::Float64> kConstB{ 2.0, -1.0, 0.5, 3.0 };
static_assert(kConstA.determinant() == -2.0);
static_assert(kConstA.trace() == 5.0);
static_assert(kConstA.transposed().m01 == 3.0);
static_assert(kConstA.adjugate().m00 == 4.0 && kConstA.adjugate().m01 == -2.0);
static_assert((kConstA * kConstB).m00 == 3.0 && (kConstA * kConstB).m01 == 5.0);
static_assert((kConstA * kConstA.inversed()).isIdentity(1.0e-12));

}   // namespace

TYPED_TEST(Matrix2x2TypedTest, DefaultConstructor)
{
    using T = TypeParam;
    const Matrix2x2<T> m{};
    EXPECT_EQ(m.m00, T(0.0));
    EXPECT_EQ(m.m01, T(0.0));
    EXPECT_EQ(m.m10, T(0.0));
    EXPECT_EQ(m.m11, T(0.0));
}

TYPED_TEST(Matrix2x2TypedTest, DiagonalConstructor)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(3.5) };
    EXPECT_EQ(m.m00, T(3.5));
    EXPECT_EQ(m.m01, T(0.0));
    EXPECT_EQ(m.m10, T(0.0));
    EXPECT_EQ(m.m11, T(3.5));
}

TYPED_TEST(Matrix2x2TypedTest, ScalarEntriesConstructor)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    EXPECT_EQ(m.m00, T(1.0));
    EXPECT_EQ(m.m01, T(2.0));
    EXPECT_EQ(m.m10, T(3.0));
    EXPECT_EQ(m.m11, T(4.0));
}

TYPED_TEST(Matrix2x2TypedTest, RowVectorsConstructor)
{
    using T = TypeParam;
    const Matrix2x2<T> m{
        Vector2<T>{ T(1.0), T(2.0) },
        Vector2<T>{ T(3.0), T(4.0) }
    };
    // clang-format off
    EXPECT_EQ(m, (Matrix2x2<T>{ T(1.0), T(2.0), T(3.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, Zero)
{
    using T = TypeParam;
    EXPECT_EQ(Matrix2x2<T>::zero(), Matrix2x2<T>{});
}

TYPED_TEST(Matrix2x2TypedTest, Identity)
{
    using T = TypeParam;
    const Matrix2x2<T> id = Matrix2x2<T>::identity();
    // clang-format off
    EXPECT_EQ(id, (Matrix2x2<T>{ T(1.0), T(0.0), T(0.0), T(1.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, FromRows)
{
    using T = TypeParam;
    const Matrix2x2<T> m = Matrix2x2<T>::fromRows(Vector2<T>{ T(1.0), T(2.0) }, Vector2<T>{ T(3.0), T(4.0) });
    // clang-format off
    EXPECT_EQ(m, (Matrix2x2<T>{ T(1.0), T(2.0), T(3.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, FromColumns)
{
    using T = TypeParam;
    const Matrix2x2<T> m = Matrix2x2<T>::fromColumns(Vector2<T>{ T(1.0), T(3.0) }, Vector2<T>{ T(2.0), T(4.0) });
    // clang-format off
    EXPECT_EQ(m, (Matrix2x2<T>{ T(1.0), T(2.0), T(3.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, ScaleScalars)
{
    using T = TypeParam;
    const Matrix2x2<T> s = Matrix2x2<T>::scale(T(2.0), T(3.0));
    // clang-format off
    EXPECT_EQ(s, (Matrix2x2<T>{ T(2.0), T(0.0), T(0.0), T(3.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, ScaleVector)
{
    using T = TypeParam;
    const Matrix2x2<T> s = Matrix2x2<T>::scale(Vector2<T>{ T(2.0), T(3.0) });
    EXPECT_EQ(s, Matrix2x2<T>::scale(T(2.0), T(3.0)));
}

TYPED_TEST(Matrix2x2TypedTest, Rotation)
{
    using T = TypeParam;
    const Matrix2x2<T> rot90 = Matrix2x2<T>::rotation(Constants<T>::halfPi);
    const Vector2<T> v = rot90 * Vector2<T>{ T(1.0), T(0.0) };
    EXPECT_NEAR(v.x, T(0.0), this->kEps);
    EXPECT_NEAR(v.y, T(1.0), this->kEps);
    EXPECT_TRUE(rot90.inversed().isNearlyEqual(rot90.transposed(), this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, Shear)
{
    using T = TypeParam;
    const Matrix2x2<T> sh = Matrix2x2<T>::shear(T(2.0), T(-1.0));
    const Vector2<T> v = sh * Vector2<T>{ T(3.0), T(4.0) };
    EXPECT_NEAR(v.x, T(11.0), this->kEps);
    EXPECT_NEAR(v.y, T(1.0), this->kEps);
}

TYPED_TEST(Matrix2x2TypedTest, DataPointer)
{
    using T = TypeParam;
    Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    EXPECT_EQ(m.data()[0], T(1.0));
    EXPECT_EQ(m.data()[3], T(4.0));
    m.data()[1] = T(9.0);
    const Matrix2x2<T>& cm = m;
    EXPECT_EQ(cm.data()[1], T(9.0));
}

TYPED_TEST(Matrix2x2TypedTest, ElementAccessOperator)
{
    using T = TypeParam;
    Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    m(0, 1) = T(8.0);
    const Matrix2x2<T>& cm = m;
    EXPECT_EQ(cm(0, 1), T(8.0));
    EXPECT_EQ(cm(1, 0), T(3.0));
}

TYPED_TEST(Matrix2x2TypedTest, GetAndSetRow)
{
    using T = TypeParam;
    Matrix2x2<T> m = Matrix2x2<T>::zero();
    m.setRow(0, Vector2<T>{ T(1.0), T(2.0) });
    m.setRow(1, Vector2<T>{ T(3.0), T(4.0) });
    // clang-format off
    EXPECT_EQ(m.getRow(0), (Vector2<T>{ T(1.0), T(2.0) }));
    EXPECT_EQ(m.getRow(1), (Vector2<T>{ T(3.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, GetAndSetColumn)
{
    using T = TypeParam;
    Matrix2x2<T> m = Matrix2x2<T>::zero();
    m.setColumn(0, Vector2<T>{ T(1.0), T(3.0) });
    m.setColumn(1, Vector2<T>{ T(2.0), T(4.0) });
    // clang-format off
    EXPECT_EQ(m.getColumn(0), (Vector2<T>{ T(1.0), T(3.0) }));
    EXPECT_EQ(m.getColumn(1), (Vector2<T>{ T(2.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, Diagonal)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(2.0), T(9.0), T(8.0), T(5.0) };
    // clang-format off
    EXPECT_EQ(m.diagonal(), (Vector2<T>{ T(2.0), T(5.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, Trace)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(2.0), T(9.0), T(8.0), T(5.0) };
    EXPECT_NEAR(m.trace(), T(7.0), this->kEps);
}

TYPED_TEST(Matrix2x2TypedTest, Transposed)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    // clang-format off
    EXPECT_EQ(m.transposed(), (Matrix2x2<T>{ T(1.0), T(3.0), T(2.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, TransposeInPlace)
{
    using T = TypeParam;
    Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    m.transpose();
    // clang-format off
    EXPECT_EQ(m, (Matrix2x2<T>{ T(1.0), T(3.0), T(2.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix2x2TypedTest, Determinant)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> b{ T(2.0), T(-1.0), T(0.5), T(3.0) };
    EXPECT_NEAR(a.determinant(), T(-2.0), this->kEps);
    EXPECT_NEAR((a * b).determinant(), a.determinant() * b.determinant(), this->kEps);
}

TYPED_TEST(Matrix2x2TypedTest, Adjugate)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(2.0), T(1.0), T(5.0), T(3.0) };
    EXPECT_TRUE((a * a.adjugate()).isNearlyEqual(Matrix2x2<T>{ a.determinant() }, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, Inversed)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(2.0), T(1.0), T(5.0), T(3.0) };
    EXPECT_TRUE((a * a.inversed()).isIdentity(this->kEps));
    EXPECT_TRUE((a.inversed() * a).isIdentity(this->kEps));

    const Matrix2x2<T> singular{ T(1.0), T(2.0), T(2.0), T(4.0) };
    const Matrix2x2<T> fallback{ T(9.0) };
    EXPECT_EQ(singular.inversed(fallback), fallback);
    EXPECT_TRUE(singular.inversed().isIdentity(this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, TryInverse)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(2.0), T(1.0), T(5.0), T(3.0) };
    Matrix2x2<T> out{};
    EXPECT_TRUE(a.tryInverse(out));
    EXPECT_TRUE((a * out).isIdentity(this->kEps));

    const Matrix2x2<T> singular{ T(1.0), T(2.0), T(2.0), T(4.0) };
    const Matrix2x2<T> sentinel{ T(7.0) };
    out = sentinel;
    EXPECT_FALSE(singular.tryInverse(out));
    EXPECT_EQ(out, sentinel);
}

TYPED_TEST(Matrix2x2TypedTest, TransformVector)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Vector2<T> out = m.transformVector(Vector2<T>{ T(2.0), T(-1.0) });
    EXPECT_NEAR(out.x, T(0.0), this->kEps);
    EXPECT_NEAR(out.y, T(2.0), this->kEps);
}

TYPED_TEST(Matrix2x2TypedTest, IsNearlyEqual)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> close{ T(1.0) + T(1e-6), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> farM{ T(2.0), T(2.0), T(3.0), T(4.0) };
    EXPECT_TRUE(a.isNearlyEqual(close, T(1e-5)));
    EXPECT_FALSE(a.isNearlyEqual(farM, T(1e-5)));
}

TYPED_TEST(Matrix2x2TypedTest, IsIdentity)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix2x2<T>::identity().isIdentity(this->kEps));
    EXPECT_FALSE(Matrix2x2<T>::zero().isIdentity(this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, IsFinite)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix2x2<T>::identity().isFinite());
    EXPECT_FALSE((Matrix2x2<T>{ gp::NumericLimits<T>::quietNaN(), T(0.0), T(0.0), T(1.0) }).isFinite());
    EXPECT_FALSE((Matrix2x2<T>{ T(1.0), T(0.0), gp::NumericLimits<T>::infinity(), T(1.0) }).isFinite());
}

TYPED_TEST(Matrix2x2TypedTest, ToSimdAndFromSimd)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.5), T(-2.5), T(3.25), T(4.75) };
    EXPECT_TRUE(Matrix2x2<T>::fromSimd(a.toSimd()).isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, UnaryPlusAndMinus)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(-2.0), T(3.0), T(-4.0) };
    EXPECT_EQ(+a, a);
    EXPECT_TRUE((-a).isNearlyEqual(Matrix2x2<T>{ T(-1.0), T(2.0), T(-3.0), T(4.0) }, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, AdditionAndCompoundAdd)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> b{ T(5.0), T(6.0), T(7.0), T(8.0) };
    const Matrix2x2<T> expected{ T(6.0), T(8.0), T(10.0), T(12.0) };
    EXPECT_TRUE((a + b).isNearlyEqual(expected, this->kEps));
    Matrix2x2<T> acc = a;
    acc += b;
    EXPECT_TRUE(acc.isNearlyEqual(expected, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, SubtractionAndCompoundSub)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(5.0), T(6.0), T(7.0), T(8.0) };
    const Matrix2x2<T> b{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> expected{ T(4.0), T(4.0), T(4.0), T(4.0) };
    EXPECT_TRUE((a - b).isNearlyEqual(expected, this->kEps));
    Matrix2x2<T> acc = a;
    acc -= b;
    EXPECT_TRUE(acc.isNearlyEqual(expected, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, MatrixMultiplyAndCompoundMul)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> b{ T(2.0), T(-1.0), T(0.5), T(3.0) };
    const Matrix2x2<T> expected{ T(3.0), T(5.0), T(8.0), T(9.0) };
    EXPECT_TRUE((a * b).isNearlyEqual(expected, this->kEps));
    Matrix2x2<T> acc = a;
    acc *= b;
    EXPECT_TRUE(acc.isNearlyEqual(expected, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, ScalarMultiplyDivideAndCompounds)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    EXPECT_TRUE((a * T(2.0)).isNearlyEqual(T(2.0) * a, this->kEps));
    EXPECT_TRUE(((a * T(4.0)) / T(4.0)).isNearlyEqual(a, this->kEps));
    Matrix2x2<T> acc = a;
    acc *= T(3.0);
    acc /= T(3.0);
    EXPECT_TRUE(acc.isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, VectorMultiplyOperator)
{
    using T = TypeParam;
    const Matrix2x2<T> m{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Vector2<T> v{ T(2.0), T(-1.0) };
    EXPECT_TRUE((m * v).equals(m.transformVector(v), this->kEps));
}

TYPED_TEST(Matrix2x2TypedTest, EqualityAndInequalityOperators)
{
    using T = TypeParam;
    const Matrix2x2<T> a{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Matrix2x2<T> b{ T(1.0), T(2.0), T(3.0), T(5.0) };
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == b);
    EXPECT_TRUE(a != b);
}

}   // namespace gp::math::tests
