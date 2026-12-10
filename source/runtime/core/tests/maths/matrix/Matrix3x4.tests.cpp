// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix3x4.hpp"
#include "maths/base/Constants.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix3x4TypedTest : public ::testing::Test
{
protected:
    static constexpr InScalarType kEps =
        std::is_same_v<InScalarType, gp::Float32> ? InScalarType(1.0e-4f) : InScalarType(1.0e-10);
};

using Matrix3x4ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix3x4TypedTest, Matrix3x4ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix3x4<gp::Float64> kConstT = Matrix3x4<gp::Float64>::translation(10.0, -5.0, 3.0);
constexpr Matrix3x4<gp::Float64> kConstS = Matrix3x4<gp::Float64>::scale(2.0, 3.0, 4.0);
constexpr Matrix3x4<gp::Float64> kConstTS = kConstT * kConstS;
static_assert(kConstTS.determinant() == 24.0);
static_assert((kConstTS * kConstTS.inversed()).isIdentity(1.0e-12));

}   // namespace

TYPED_TEST(Matrix3x4TypedTest, DefaultConstructor)
{
    using T = TypeParam;
    const Matrix3x4<T> m{};
    for (gp::USize i = 0; i < 12; ++i)
    {
        EXPECT_EQ(m.data()[i], T(0.0));
    }
}

TYPED_TEST(Matrix3x4TypedTest, ScalarEntriesConstructor)
{
    using T = TypeParam;
    const Matrix3x4<T> m{ T(1.0), T(2.0), T(3.0), T(4.0),  T(5.0),  T(6.0),
                          T(7.0), T(8.0), T(9.0), T(10.0), T(11.0), T(12.0) };
    EXPECT_EQ(m.m00, T(1.0));
    EXPECT_EQ(m.m13, T(8.0));
    EXPECT_EQ(m.m23, T(12.0));
}

TYPED_TEST(Matrix3x4TypedTest, RowVectorsConstructor)
{
    using T = TypeParam;
    const Matrix3x4<T> m{
        Vector4<T>{ T(1.0),  T(2.0),  T(3.0),  T(4.0) },
        Vector4<T>{ T(5.0),  T(6.0),  T(7.0),  T(8.0) },
        Vector4<T>{ T(9.0), T(10.0), T(11.0), T(12.0) }
    };
    EXPECT_EQ(m.m03, T(4.0));
    EXPECT_EQ(m.m21, T(10.0));
}

TYPED_TEST(Matrix3x4TypedTest, LinearAndTranslationConstructor)
{
    using T = TypeParam;
    const Matrix3x3<T> lin = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> tr{ T(5.0), T(6.0), T(7.0) };
    const Matrix3x4<T> m{ lin, tr };
    EXPECT_EQ(m.toMatrix3x3(), lin);
    EXPECT_EQ(m.getTranslation(), tr);
}

TYPED_TEST(Matrix3x4TypedTest, Zero)
{
    using T = TypeParam;
    EXPECT_EQ(Matrix3x4<T>::zero(), Matrix3x4<T>{});
}

TYPED_TEST(Matrix3x4TypedTest, Identity)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix3x4<T>::identity().isIdentity(this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, TranslationScalarsAndVector)
{
    using T = TypeParam;
    const Matrix3x4<T> t1 = Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix3x4<T> t2 = Matrix3x4<T>::translation(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    EXPECT_EQ(t1, t2);
    // clang-format off
    EXPECT_EQ(t1.getTranslation(), (Vector3<T>{ T(1.0), T(2.0), T(3.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x4TypedTest, ScaleScalarsAndVector)
{
    using T = TypeParam;
    const Matrix3x4<T> s1 = Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Matrix3x4<T> s2 = Matrix3x4<T>::scale(Vector3<T>{ T(2.0), T(3.0), T(4.0) });
    EXPECT_EQ(s1, s2);
    EXPECT_NEAR(s1.determinant(), T(24.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, RotationX)
{
    using T = TypeParam;
    const Matrix3x4<T> rx = Matrix3x4<T>::rotationX(Constants<T>::halfPi);
    const Vector3<T> p = rx.transformPoint(Vector3<T>{ T(0.0), T(1.0), T(0.0) });
    EXPECT_NEAR(p.x, T(0.0), this->kEps);
    EXPECT_NEAR(p.y, T(0.0), this->kEps);
    EXPECT_NEAR(p.z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, RotationY)
{
    using T = TypeParam;
    const Matrix3x4<T> ry = Matrix3x4<T>::rotationY(Constants<T>::halfPi);
    const Vector3<T> p = ry.transformPoint(Vector3<T>{ T(0.0), T(0.0), T(1.0) });
    EXPECT_NEAR(p.x, T(1.0), this->kEps);
    EXPECT_NEAR(p.y, T(0.0), this->kEps);
    EXPECT_NEAR(p.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, RotationZ)
{
    using T = TypeParam;
    const Matrix3x4<T> rz = Matrix3x4<T>::rotationZ(Constants<T>::halfPi);
    const Vector3<T> p = rz.transformPoint(Vector3<T>{ T(1.0), T(0.0), T(0.0) });
    EXPECT_NEAR(p.x, T(0.0), this->kEps);
    EXPECT_NEAR(p.y, T(1.0), this->kEps);
    EXPECT_NEAR(p.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, RotationAxis)
{
    using T = TypeParam;
    const Matrix3x4<T> rAxis = Matrix3x4<T>::rotationAxis(Vector3<T>{ T(0.0), T(0.0), T(1.0) }, Constants<T>::halfPi);
    EXPECT_TRUE(rAxis.isNearlyEqual(Matrix3x4<T>::rotationZ(Constants<T>::halfPi), this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, Trs)
{
    using T = TypeParam;
    const Matrix3x4<T> m = Matrix3x4<T>::trs(
        Vector3<T>{ T(10.0), T(-4.0), T(7.5) },
        Vector3<T>{ T(0.0), T(1.0), T(1.0) }.getSafeNormal(),
        T(0.9),
        Vector3<T>{ T(2.0), T(0.5), T(3.0) }
    );
    // clang-format off
    EXPECT_EQ(m.getTranslation(), (Vector3<T>{ T(10.0), T(-4.0), T(7.5) }));
    // clang-format on
    EXPECT_NEAR(m.determinant(), T(3.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, DataPointer)
{
    using T = TypeParam;
    Matrix3x4<T> m = Matrix3x4<T>::identity();
    m.data()[3] = T(9.0);
    const Matrix3x4<T>& cm = m;
    EXPECT_EQ(cm.data()[3], T(9.0));
}

TYPED_TEST(Matrix3x4TypedTest, ElementAccessOperator)
{
    using T = TypeParam;
    Matrix3x4<T> m = Matrix3x4<T>::identity();
    m(2, 3) = T(15.0);
    const Matrix3x4<T>& cm = m;
    EXPECT_EQ(cm(2, 3), T(15.0));
}

TYPED_TEST(Matrix3x4TypedTest, GetAndSetRow)
{
    using T = TypeParam;
    Matrix3x4<T> m = Matrix3x4<T>::zero();
    m.setRow(0, Vector4<T>{ T(1.0), T(2.0), T(3.0), T(4.0) });
    m.setRow(1, Vector4<T>{ T(5.0), T(6.0), T(7.0), T(8.0) });
    m.setRow(2, Vector4<T>{ T(9.0), T(10.0), T(11.0), T(12.0) });
    // clang-format off
    EXPECT_EQ(m.getRow(0), (Vector4<T>{ T(1.0), T(2.0), T(3.0), T(4.0) }));
    EXPECT_EQ(m.getRow(1), (Vector4<T>{ T(5.0), T(6.0), T(7.0), T(8.0) }));
    EXPECT_EQ(m.getRow(2), (Vector4<T>{ T(9.0), T(10.0), T(11.0), T(12.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x4TypedTest, GetAndSetColumn)
{
    using T = TypeParam;
    Matrix3x4<T> m = Matrix3x4<T>::zero();
    m.setColumn(0, Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    m.setColumn(1, Vector3<T>{ T(4.0), T(5.0), T(6.0) });
    m.setColumn(2, Vector3<T>{ T(7.0), T(8.0), T(9.0) });
    m.setColumn(3, Vector3<T>{ T(10.0), T(11.0), T(12.0) });
    // clang-format off
    EXPECT_EQ(m.getColumn(0), (Vector3<T>{ T(1.0), T(2.0), T(3.0) }));
    EXPECT_EQ(m.getColumn(1), (Vector3<T>{ T(4.0), T(5.0), T(6.0) }));
    EXPECT_EQ(m.getColumn(2), (Vector3<T>{ T(7.0), T(8.0), T(9.0) }));
    EXPECT_EQ(m.getColumn(3), (Vector3<T>{ T(10.0), T(11.0), T(12.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x4TypedTest, ToMatrix3x3)
{
    using T = TypeParam;
    const Matrix3x3<T> lin = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Matrix3x4<T> m{
        lin, Vector3<T>{ T(1.0), T(2.0), T(3.0) }
    };
    EXPECT_EQ(m.toMatrix3x3(), lin);
}

TYPED_TEST(Matrix3x4TypedTest, GetAndSetTranslation)
{
    using T = TypeParam;
    Matrix3x4<T> m = Matrix3x4<T>::identity();
    m.setTranslation(Vector3<T>{ T(-1.0), T(-2.0), T(-3.0) });
    // clang-format off
    EXPECT_EQ(m.getTranslation(), (Vector3<T>{ T(-1.0), T(-2.0), T(-3.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x4TypedTest, Determinant)
{
    using T = TypeParam;
    const Matrix3x4<T> m =
        Matrix3x4<T>::translation(T(5.0), T(6.0), T(7.0)) * Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    EXPECT_NEAR(m.determinant(), T(24.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, Inversed)
{
    using T = TypeParam;
    const Matrix3x4<T> m = Matrix3x4<T>::trs(
        Vector3<T>{ T(10.0), T(-4.0), T(7.5) },
        Vector3<T>{ T(0.0), T(1.0), T(1.0) }.getSafeNormal(),
        T(0.9),
        Vector3<T>{ T(2.0), T(0.5), T(3.0) }
    );
    EXPECT_TRUE((m * m.inversed()).isIdentity(this->kEps));
    EXPECT_TRUE((m.inversed() * m).isIdentity(this->kEps));

    const Matrix3x4<T> singular = Matrix3x4<T>::scale(T(0.0), T(1.0), T(1.0));
    const Matrix3x4<T> fallback = Matrix3x4<T>::translation(T(9.0), T(8.0), T(7.0));
    EXPECT_EQ(singular.inversed(fallback), fallback);
    EXPECT_TRUE(singular.inversed().isIdentity(this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, TryInverse)
{
    using T = TypeParam;
    const Matrix3x4<T> m =
        Matrix3x4<T>::translation(T(3.0), T(4.0), T(5.0)) * Matrix3x4<T>::scale(T(2.0), T(2.0), T(2.0));
    Matrix3x4<T> out{};
    EXPECT_TRUE(m.tryInverse(out));
    EXPECT_TRUE((m * out).isIdentity(this->kEps));

    const Matrix3x4<T> singular = Matrix3x4<T>::scale(T(0.0), T(1.0), T(1.0));
    const Matrix3x4<T> sentinel = Matrix3x4<T>::translation(T(9.0), T(8.0), T(7.0));
    out = sentinel;
    EXPECT_FALSE(singular.tryInverse(out));
    EXPECT_EQ(out, sentinel);
}

TYPED_TEST(Matrix3x4TypedTest, TransformPoint)
{
    using T = TypeParam;
    const Matrix3x4<T> m =
        Matrix3x4<T>::translation(T(10.0), T(20.0), T(30.0)) * Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> pt = m.transformPoint(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    EXPECT_NEAR(pt.x, T(12.0), this->kEps);
    EXPECT_NEAR(pt.y, T(26.0), this->kEps);
    EXPECT_NEAR(pt.z, T(42.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, TransformDirection)
{
    using T = TypeParam;
    const Matrix3x4<T> m =
        Matrix3x4<T>::translation(T(10.0), T(20.0), T(30.0)) * Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> dir = m.transformDirection(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    EXPECT_NEAR(dir.x, T(2.0), this->kEps);
    EXPECT_NEAR(dir.y, T(6.0), this->kEps);
    EXPECT_NEAR(dir.z, T(12.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, IsNearlyEqual)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::identity();
    Matrix3x4<T> close = a;
    close.m03 = T(1e-6);
    EXPECT_TRUE(a.isNearlyEqual(close, T(1e-5)));
    EXPECT_FALSE(a.isNearlyEqual(Matrix3x4<T>::zero(), T(1e-5)));
}

TYPED_TEST(Matrix3x4TypedTest, IsIdentity)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix3x4<T>::identity().isIdentity(this->kEps));
    EXPECT_FALSE(Matrix3x4<T>::zero().isIdentity(this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, IsFinite)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix3x4<T>::identity().isFinite());
    Matrix3x4<T> nanM = Matrix3x4<T>::identity();
    nanM.m03 = gp::NumericLimits<T>::quietNaN();
    EXPECT_FALSE(nanM.isFinite());
    Matrix3x4<T> infM = Matrix3x4<T>::identity();
    infM.m21 = gp::NumericLimits<T>::infinity();
    EXPECT_FALSE(infM.isFinite());
}

TYPED_TEST(Matrix3x4TypedTest, ToSimdAndFromSimd)
{
    using T = TypeParam;
    const Matrix3x4<T> m = Matrix3x4<T>::trs(
        Vector3<T>{ T(1.0), T(2.0), T(3.0) },
        Vector3<T>{ T(0.0), T(1.0), T(0.0) },
        T(0.5),
        Vector3<T>{ T(2.0), T(3.0), T(4.0) }
    );
    EXPECT_TRUE(Matrix3x4<T>::fromSimd(m.toSimd()).isNearlyEqual(m, this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, UnaryPlusAndMinus)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::translation(T(1.0), T(-2.0), T(3.0));
    EXPECT_EQ(+a, a);
    EXPECT_TRUE((a + (-a)).isNearlyEqual(Matrix3x4<T>::zero(), this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, AdditionAndCompoundAdd)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix3x4<T> b = Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    Matrix3x4<T> acc = a;
    acc += b;
    EXPECT_TRUE(acc.isNearlyEqual(a + b, this->kEps));
    EXPECT_NEAR((a + b).m03, T(1.0), this->kEps);
    EXPECT_NEAR((a + b).m00, T(3.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, SubtractionAndCompoundSub)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix3x4<T> b = Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    Matrix3x4<T> acc = a + b;
    acc -= b;
    EXPECT_TRUE(acc.isNearlyEqual(a, this->kEps));
    EXPECT_TRUE(((a + b) - b).isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, MatrixMultiplyAndCompoundMul)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix3x4<T> b = Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    Matrix3x4<T> acc = a;
    acc *= b;
    EXPECT_TRUE(acc.isNearlyEqual(a * b, this->kEps));
    // clang-format off
    EXPECT_EQ((a * b).getTranslation(), (Vector3<T>{ T(1.0), T(2.0), T(3.0) }));
    // clang-format on
}

TYPED_TEST(Matrix3x4TypedTest, ScalarMultiplyDivideAndCompounds)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0));
    EXPECT_TRUE((a * T(2.5)).isNearlyEqual(T(2.5) * a, this->kEps));
    EXPECT_TRUE(((a * T(4.0)) / T(4.0)).isNearlyEqual(a, this->kEps));
    Matrix3x4<T> acc = a;
    acc *= T(3.0);
    acc /= T(3.0);
    EXPECT_TRUE(acc.isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, Vector4MultiplyOperator)
{
    using T = TypeParam;
    const Matrix3x4<T> m =
        Matrix3x4<T>::translation(T(10.0), T(20.0), T(30.0)) * Matrix3x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> pt{ T(1.0), T(2.0), T(3.0) };
    const Vector3<T> out = m * Vector4<T>{ pt.x, pt.y, pt.z, T(1.0) };
    EXPECT_TRUE(out.equals(m.transformPoint(pt), this->kEps));
}

TYPED_TEST(Matrix3x4TypedTest, EqualityAndInequalityOperators)
{
    using T = TypeParam;
    const Matrix3x4<T> a = Matrix3x4<T>::identity();
    const Matrix3x4<T> b = Matrix3x4<T>::zero();
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == b);
    EXPECT_TRUE(a != b);
}

TYPED_TEST(Matrix3x4TypedTest, GetScale)
{
    using T = TypeParam;
    const Matrix3x4<T> m = Matrix3x4<T>::trs(
        Vector3<T>{ T(10.0), T(-5.0), T(2.0) },
        Vector3<T>{ T(0.0), T(1.0), T(0.0) },
        T(0.7),
        Vector3<T>{ T(2.0), T(3.0), T(4.0) }
    );
    const Vector3<T> s = m.getScale();
    EXPECT_NEAR(s.x, T(2.0), this->kEps);
    EXPECT_NEAR(s.y, T(3.0), this->kEps);
    EXPECT_NEAR(s.z, T(4.0), this->kEps);
}

TYPED_TEST(Matrix3x4TypedTest, InversedRigid)
{
    using T = TypeParam;
    const Matrix3x4<T> rigid = Matrix3x4<T>::trs(
        Vector3<T>{ T(10.0), T(-4.0), T(7.5) },
        Vector3<T>{ T(1.0), T(2.0), T(3.0) }.getSafeNormal(),
        T(1.1),
        Vector3<T>{ T(1.0), T(1.0), T(1.0) }
    );
    const Matrix3x4<T> inv = rigid.inversedRigid();
    EXPECT_TRUE((rigid * inv).isIdentity(this->kEps));
    EXPECT_TRUE((inv * rigid).isIdentity(this->kEps));
}

}   // namespace gp::math::tests
