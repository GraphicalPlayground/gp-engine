// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix3x3.hpp"
#include "maths/base/Constants.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix3x3TypedTest : public ::testing::Test
{
protected:
    static constexpr InScalarType kEps =
        std::is_same_v<InScalarType, gp::Float32> ? InScalarType(1.0e-4f) : InScalarType(1.0e-10);
};

using Matrix3x3ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix3x3TypedTest, Matrix3x3ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix3x3<gp::Float64> kConstM3{ 2.0, 1.0, 0.0, -1.0, 3.0, 2.0, 0.5, -2.0, 4.0 };
static_assert(kConstM3.trace() == 9.0);
static_assert(kConstM3.transposed().m01 == -1.0);
static_assert((kConstM3 * kConstM3.inversed()).isIdentity(1.0e-12));

}   // namespace

TYPED_TEST(Matrix3x3TypedTest, DefaultConstructor)
{
    using T = TypeParam;
    const Matrix3x3<T> m{};
    for (gp::USize i = 0; i < 9; ++i)
    {
        EXPECT_EQ(m.data()[i], T(0.0));
    }
}

TYPED_TEST(Matrix3x3TypedTest, DiagonalConstructor)
{
    using T = TypeParam;
    const Matrix3x3<T> m{ T(4.0) };
    // clang-format off
    EXPECT_EQ(m.diagonal(), (Vector3<T>{ T(4.0), T(4.0), T(4.0) }));
    // clang-format on
    EXPECT_EQ(m.m01, T(0.0));
    EXPECT_EQ(m.m20, T(0.0));
}

TYPED_TEST(Matrix3x3TypedTest, ScalarEntriesConstructor)
{
    using T = TypeParam;
    const Matrix3x3<T> m{ T(1.0), T(2.0), T(3.0), T(4.0), T(5.0), T(6.0), T(7.0), T(8.0), T(9.0) };
    EXPECT_EQ(m.m00, T(1.0));
    EXPECT_EQ(m.m11, T(5.0));
    EXPECT_EQ(m.m22, T(9.0));
}

TYPED_TEST(Matrix3x3TypedTest, RowVectorsConstructor)
{
    using T = TypeParam;
    const Matrix3x3<T> m{
        Vector3<T>{ T(1.0), T(2.0), T(3.0) },
        Vector3<T>{ T(4.0), T(5.0), T(6.0) },
        Vector3<T>{ T(7.0), T(8.0), T(9.0) }
    };
    // clang-format off
    EXPECT_EQ(m, (Matrix3x3<T>{ T(1.0), T(2.0), T(3.0), T(4.0), T(5.0), T(6.0), T(7.0), T(8.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, Zero)
{
    using T = TypeParam;
    EXPECT_EQ(Matrix3x3<T>::zero(), Matrix3x3<T>{});
}

TYPED_TEST(Matrix3x3TypedTest, Identity)
{
    using T = TypeParam;
    EXPECT_EQ(Matrix3x3<T>::identity(), Matrix3x3<T>{ T(1.0) });
}

TYPED_TEST(Matrix3x3TypedTest, FromRows)
{
    using T = TypeParam;
    const Matrix3x3<T> m = Matrix3x3<T>::fromRows(
        Vector3<T>{ T(1.0), T(2.0), T(3.0) }, Vector3<T>{ T(4.0), T(5.0), T(6.0) }, Vector3<T>{ T(7.0), T(8.0), T(9.0) }
    );
    EXPECT_EQ(m.m12, T(6.0));
    EXPECT_EQ(m.m20, T(7.0));
}

TYPED_TEST(Matrix3x3TypedTest, FromColumns)
{
    using T = TypeParam;
    const Matrix3x3<T> m = Matrix3x3<T>::fromColumns(
        Vector3<T>{ T(1.0), T(4.0), T(7.0) }, Vector3<T>{ T(2.0), T(5.0), T(8.0) }, Vector3<T>{ T(3.0), T(6.0), T(9.0) }
    );
    // clang-format off
    EXPECT_EQ(m, (Matrix3x3<T>{ T(1.0), T(2.0), T(3.0), T(4.0), T(5.0), T(6.0), T(7.0), T(8.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, ScaleScalars)
{
    using T = TypeParam;
    const Matrix3x3<T> s = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    // clang-format off
    EXPECT_EQ(s.diagonal(), (Vector3<T>{ T(2.0), T(3.0), T(4.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, ScaleVector)
{
    using T = TypeParam;
    // clang-format off
    EXPECT_EQ(Matrix3x3<T>::scale(Vector3<T>{ T(2.0), T(3.0), T(4.0) }), Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0)));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, RotationX)
{
    using T = TypeParam;
    const Matrix3x3<T> rx = Matrix3x3<T>::rotationX(Constants<T>::halfPi);
    const Vector3<T> v = rx * Vector3<T>{ T(0.0), T(1.0), T(0.0) };
    EXPECT_NEAR(v.x, T(0.0), this->kEps);
    EXPECT_NEAR(v.y, T(0.0), this->kEps);
    EXPECT_NEAR(v.z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix3x3TypedTest, RotationY)
{
    using T = TypeParam;
    const Matrix3x3<T> ry = Matrix3x3<T>::rotationY(Constants<T>::halfPi);
    const Vector3<T> v = ry * Vector3<T>{ T(0.0), T(0.0), T(1.0) };
    EXPECT_NEAR(v.x, T(1.0), this->kEps);
    EXPECT_NEAR(v.y, T(0.0), this->kEps);
    EXPECT_NEAR(v.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix3x3TypedTest, RotationZ)
{
    using T = TypeParam;
    const Matrix3x3<T> rz = Matrix3x3<T>::rotationZ(Constants<T>::halfPi);
    const Vector3<T> v = rz * Vector3<T>{ T(1.0), T(0.0), T(0.0) };
    EXPECT_NEAR(v.x, T(0.0), this->kEps);
    EXPECT_NEAR(v.y, T(1.0), this->kEps);
    EXPECT_NEAR(v.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix3x3TypedTest, RotationAxis)
{
    using T = TypeParam;
    // clang-format off
    const Matrix3x3<T> rAxis = Matrix3x3<T>::rotationAxis(Vector3<T>{ T(0.0), T(0.0), T(1.0) }, Constants<T>::halfPi);
    // clang-format on
    EXPECT_TRUE(rAxis.isNearlyEqual(Matrix3x3<T>::rotationZ(Constants<T>::halfPi), this->kEps));

    // clang-format off
    const Matrix3x3<T> rArb = Matrix3x3<T>::rotationAxis(Vector3<T>{ T(1.0), T(2.0), T(3.0) }.getSafeNormal(), T(1.1));
    // clang-format on
    EXPECT_TRUE(rArb.inversed().isNearlyEqual(rArb.transposed(), this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, FromQuaternion)
{
    using T = TypeParam;
    const T s = std::sin(Constants<T>::halfPi * T(0.5));
    const T c = std::cos(Constants<T>::halfPi * T(0.5));
    const Matrix3x3<T> rQuat = Matrix3x3<T>::fromQuaternion(T(0.0), T(0.0), s, c);
    EXPECT_TRUE(rQuat.isNearlyEqual(Matrix3x3<T>::rotationZ(Constants<T>::halfPi), this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, DataPointer)
{
    using T = TypeParam;
    Matrix3x3<T> m{ T(1.0), T(2.0), T(3.0), T(4.0), T(5.0), T(6.0), T(7.0), T(8.0), T(9.0) };
    m.data()[4] = T(55.0);
    const Matrix3x3<T>& cm = m;
    EXPECT_EQ(cm.data()[4], T(55.0));
}

TYPED_TEST(Matrix3x3TypedTest, ElementAccessOperator)
{
    using T = TypeParam;
    Matrix3x3<T> m = Matrix3x3<T>::identity();
    m(1, 2) = T(42.0);
    const Matrix3x3<T>& cm = m;
    EXPECT_EQ(cm(1, 2), T(42.0));
}

TYPED_TEST(Matrix3x3TypedTest, GetAndSetRow)
{
    using T = TypeParam;
    Matrix3x3<T> m = Matrix3x3<T>::zero();
    m.setRow(0, Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    m.setRow(1, Vector3<T>{ T(4.0), T(5.0), T(6.0) });
    m.setRow(2, Vector3<T>{ T(7.0), T(8.0), T(9.0) });
    // clang-format off
    EXPECT_EQ(m.getRow(0), (Vector3<T>{ T(1.0), T(2.0), T(3.0) }));
    // clang-format on
    // clang-format off
    EXPECT_EQ(m.getRow(1), (Vector3<T>{ T(4.0), T(5.0), T(6.0) }));
    // clang-format on
    // clang-format off
    EXPECT_EQ(m.getRow(2), (Vector3<T>{ T(7.0), T(8.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, GetAndSetColumn)
{
    using T = TypeParam;
    Matrix3x3<T> m = Matrix3x3<T>::zero();
    m.setColumn(0, Vector3<T>{ T(1.0), T(4.0), T(7.0) });
    m.setColumn(1, Vector3<T>{ T(2.0), T(5.0), T(8.0) });
    m.setColumn(2, Vector3<T>{ T(3.0), T(6.0), T(9.0) });
    // clang-format off
    EXPECT_EQ(m.getColumn(0), (Vector3<T>{ T(1.0), T(4.0), T(7.0) }));
    // clang-format on
    // clang-format off
    EXPECT_EQ(m.getColumn(1), (Vector3<T>{ T(2.0), T(5.0), T(8.0) }));
    // clang-format on
    // clang-format off
    EXPECT_EQ(m.getColumn(2), (Vector3<T>{ T(3.0), T(6.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, Diagonal)
{
    using T = TypeParam;
    const Matrix3x3<T> m{ T(2.0), T(0.0), T(0.0), T(0.0), T(5.0), T(0.0), T(0.0), T(0.0), T(9.0) };
    // clang-format off
    EXPECT_EQ(m.diagonal(), (Vector3<T>{ T(2.0), T(5.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, Trace)
{
    using T = TypeParam;
    const Matrix3x3<T> m{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    EXPECT_NEAR(m.trace(), T(9.0), this->kEps);
}

TYPED_TEST(Matrix3x3TypedTest, GetScale)
{
    using T = TypeParam;
    const Matrix3x3<T> m = Matrix3x3<T>::rotationAxis(Vector3<T>{ T(1.0), T(2.0), T(3.0) }.getSafeNormal(), T(0.8)) *
                           Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> s = m.getScale();
    EXPECT_NEAR(s.x, T(2.0), this->kEps);
    EXPECT_NEAR(s.y, T(3.0), this->kEps);
    EXPECT_NEAR(s.z, T(4.0), this->kEps);
}

TYPED_TEST(Matrix3x3TypedTest, RemoveScale)
{
    using T = TypeParam;
    const Matrix3x3<T> rot = Matrix3x3<T>::rotationAxis(Vector3<T>{ T(1.0), T(2.0), T(3.0) }.getSafeNormal(), T(0.8));
    const Matrix3x3<T> scaled = rot * Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Matrix3x3<T> unscaled = scaled.removeScale();
    EXPECT_TRUE(unscaled.isNearlyEqual(rot, this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, Transposed)
{
    using T = TypeParam;
    const Matrix3x3<T> m{ T(1.0), T(2.0), T(3.0), T(4.0), T(5.0), T(6.0), T(7.0), T(8.0), T(9.0) };
    // clang-format off
    EXPECT_EQ(m.transposed(), (Matrix3x3<T>{ T(1.0), T(4.0), T(7.0), T(2.0), T(5.0), T(8.0), T(3.0), T(6.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, TransposeInPlace)
{
    using T = TypeParam;
    Matrix3x3<T> m{ T(1.0), T(2.0), T(3.0), T(4.0), T(5.0), T(6.0), T(7.0), T(8.0), T(9.0) };
    m.transpose();
    // clang-format off
    EXPECT_EQ(m, (Matrix3x3<T>{ T(1.0), T(4.0), T(7.0), T(2.0), T(5.0), T(8.0), T(3.0), T(6.0), T(9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x3TypedTest, Determinant)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    const Matrix3x3<T> b{ T(1.0), T(-1.0), T(2.0), T(0.0), T(2.0), T(1.0), T(3.0), T(0.5), T(-1.0) };
    EXPECT_NEAR((a * b).determinant(), a.determinant() * b.determinant(), this->kEps * T(10.0));
}

TYPED_TEST(Matrix3x3TypedTest, Cofactor)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    EXPECT_TRUE(a.cofactor().transposed().isNearlyEqual(a.adjugate(), this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, Adjugate)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    EXPECT_TRUE((a * a.adjugate()).isNearlyEqual(Matrix3x3<T>{ a.determinant() }, this->kEps * T(10.0)));
}

TYPED_TEST(Matrix3x3TypedTest, Inversed)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    EXPECT_TRUE((a * a.inversed()).isIdentity(this->kEps));
    EXPECT_TRUE((a.inversed() * a).isIdentity(this->kEps));

    const Matrix3x3<T> singular{ T(1.0), T(2.0), T(3.0), T(2.0), T(4.0), T(6.0), T(0.0), T(0.0), T(1.0) };
    const Matrix3x3<T> fallback{ T(5.0) };
    EXPECT_EQ(singular.inversed(fallback), fallback);
    EXPECT_TRUE(singular.inversed().isIdentity(this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, TryInverse)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    Matrix3x3<T> out{};
    EXPECT_TRUE(a.tryInverse(out));
    EXPECT_TRUE((a * out).isIdentity(this->kEps));

    const Matrix3x3<T> singular{ T(1.0), T(2.0), T(3.0), T(2.0), T(4.0), T(6.0), T(0.0), T(0.0), T(1.0) };
    const Matrix3x3<T> sentinel{ T(5.0) };
    out = sentinel;
    EXPECT_FALSE(singular.tryInverse(out));
    EXPECT_EQ(out, sentinel);
}

TYPED_TEST(Matrix3x3TypedTest, TransformVector)
{
    using T = TypeParam;
    const Matrix3x3<T> s = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    // clang-format off
    const Vector3<T> out = s.transformVector(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    // clang-format on
    EXPECT_NEAR(out.x, T(2.0), this->kEps);
    EXPECT_NEAR(out.y, T(6.0), this->kEps);
    EXPECT_NEAR(out.z, T(12.0), this->kEps);
}

TYPED_TEST(Matrix3x3TypedTest, IsNearlyEqual)
{
    using T = TypeParam;
    const Matrix3x3<T> a = Matrix3x3<T>::identity();
    Matrix3x3<T> close = a;
    close.m12 = T(1e-6);
    EXPECT_TRUE(a.isNearlyEqual(close, T(1e-5)));
    EXPECT_FALSE(a.isNearlyEqual(Matrix3x3<T>::zero(), T(1e-5)));
}

TYPED_TEST(Matrix3x3TypedTest, IsIdentity)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix3x3<T>::identity().isIdentity(this->kEps));
    EXPECT_FALSE(Matrix3x3<T>::zero().isIdentity(this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, IsFinite)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix3x3<T>::identity().isFinite());
    Matrix3x3<T> nanM = Matrix3x3<T>::identity();
    nanM.m12 = gp::NumericLimits<T>::quietNaN();
    EXPECT_FALSE(nanM.isFinite());
    Matrix3x3<T> infM = Matrix3x3<T>::identity();
    infM.m21 = gp::NumericLimits<T>::infinity();
    EXPECT_FALSE(infM.isFinite());
}

TYPED_TEST(Matrix3x3TypedTest, ToSimdAndFromSimd)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    EXPECT_TRUE(Matrix3x3<T>::fromSimd(a.toSimd()).isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, UnaryPlusAndMinus)
{
    using T = TypeParam;
    const Matrix3x3<T> a = Matrix3x3<T>::scale(T(1.0), T(-2.0), T(3.0));
    EXPECT_EQ(+a, a);
    EXPECT_TRUE((a + (-a)).isNearlyEqual(Matrix3x3<T>::zero(), this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, AdditionAndCompoundAdd)
{
    using T = TypeParam;
    const Matrix3x3<T> a = Matrix3x3<T>::identity();
    const Matrix3x3<T> b = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Matrix3x3<T> expected = Matrix3x3<T>::scale(T(3.0), T(4.0), T(5.0));
    EXPECT_TRUE((a + b).isNearlyEqual(expected, this->kEps));
    Matrix3x3<T> acc = a;
    acc += b;
    EXPECT_TRUE(acc.isNearlyEqual(expected, this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, SubtractionAndCompoundSub)
{
    using T = TypeParam;
    const Matrix3x3<T> a = Matrix3x3<T>::scale(T(3.0), T(4.0), T(5.0));
    const Matrix3x3<T> b = Matrix3x3<T>::identity();
    const Matrix3x3<T> expected = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    EXPECT_TRUE((a - b).isNearlyEqual(expected, this->kEps));
    Matrix3x3<T> acc = a;
    acc -= b;
    EXPECT_TRUE(acc.isNearlyEqual(expected, this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, MatrixMultiplyAndCompoundMul)
{
    using T = TypeParam;
    const Matrix3x3<T> a = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Matrix3x3<T> b = Matrix3x3<T>::scale(T(5.0), T(6.0), T(7.0));
    const Matrix3x3<T> expected = Matrix3x3<T>::scale(T(10.0), T(18.0), T(28.0));
    EXPECT_TRUE((a * b).isNearlyEqual(expected, this->kEps));
    Matrix3x3<T> acc = a;
    acc *= b;
    EXPECT_TRUE(acc.isNearlyEqual(expected, this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, ScalarMultiplyDivideAndCompounds)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    EXPECT_TRUE((a * T(2.5)).isNearlyEqual(T(2.5) * a, this->kEps));
    EXPECT_TRUE(((a * T(4.0)) / T(4.0)).isNearlyEqual(a, this->kEps));
    Matrix3x3<T> acc = a;
    acc *= T(2.0);
    acc /= T(2.0);
    EXPECT_TRUE(acc.isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, VectorMultiplyOperator)
{
    using T = TypeParam;
    const Matrix3x3<T> a{ T(2.0), T(1.0), T(0.0), T(-1.0), T(3.0), T(2.0), T(0.5), T(-2.0), T(4.0) };
    const Vector3<T> v{ T(1.0), T(-2.0), T(3.0) };
    EXPECT_TRUE((a * v).equals(a.transformVector(v), this->kEps));
}

TYPED_TEST(Matrix3x3TypedTest, EqualityAndInequalityOperators)
{
    using T = TypeParam;
    const Matrix3x3<T> a = Matrix3x3<T>::identity();
    const Matrix3x3<T> b = Matrix3x3<T>::zero();
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == b);
    EXPECT_TRUE(a != b);
}

}   // namespace gp::math::tests
