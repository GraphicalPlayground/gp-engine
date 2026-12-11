// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/matrix/Matrix4x4.hpp"
#include "maths/base/Constants.hpp"
#include "maths/geometry/primitives/Frustum.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

template <typename InScalarType>
class Matrix4x4TypedTest : public ::testing::Test
{
protected:
    static constexpr InScalarType kEps =
        std::is_same_v<InScalarType, gp::Float32> ? InScalarType(1.0e-4f) : InScalarType(1.0e-10);
};

using Matrix4x4ScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(Matrix4x4TypedTest, Matrix4x4ScalarTypes);

// Compile-time constexpr verification
constexpr Matrix4x4<gp::Float64> kConstM4{ 2.0, 1.0,  0.0, 0.5, -1.0, 3.0, 2.0,  -0.25,
                                           0.5, -2.0, 4.0, 1.0, 1.0,  2.0, -1.0, 3.0 };
static_assert(kConstM4.trace() == 12.0);
static_assert(kConstM4.transposed().m03 == 1.0);
static_assert((kConstM4 * kConstM4.inversed()).isIdentity(1.0e-11));

}   // namespace

TYPED_TEST(Matrix4x4TypedTest, DefaultConstructor)
{
    using T = TypeParam;
    const Matrix4x4<T> m{};
    for (gp::USize i = 0; i < 16; ++i)
    {
        EXPECT_EQ(m.data()[i], T(0.0));
    }
}

TYPED_TEST(Matrix4x4TypedTest, DiagonalConstructor)
{
    using T = TypeParam;
    const Matrix4x4<T> m{ T(5.0) };
    // clang-format off
    EXPECT_EQ(m.diagonal(), (Vector4<T>{ T(5.0), T(5.0), T(5.0), T(5.0) }));
    // clang-format on
    EXPECT_EQ(m.m01, T(0.0));
    EXPECT_EQ(m.m30, T(0.0));
}

TYPED_TEST(Matrix4x4TypedTest, ScalarEntriesConstructor)
{
    using T = TypeParam;
    const Matrix4x4<T> m{ T(1.0), T(2.0),  T(3.0),  T(4.0),  T(5.0),  T(6.0),  T(7.0),  T(8.0),
                          T(9.0), T(10.0), T(11.0), T(12.0), T(13.0), T(14.0), T(15.0), T(16.0) };
    EXPECT_EQ(m.m00, T(1.0));
    EXPECT_EQ(m.m12, T(7.0));
    EXPECT_EQ(m.m33, T(16.0));
}

TYPED_TEST(Matrix4x4TypedTest, RowVectorsConstructor)
{
    using T = TypeParam;
    const Matrix4x4<T> m{
        Vector4<T>{  T(1.0),  T(2.0),  T(3.0),  T(4.0) },
        Vector4<T>{  T(5.0),  T(6.0),  T(7.0),  T(8.0) },
        Vector4<T>{  T(9.0), T(10.0), T(11.0), T(12.0) },
        Vector4<T>{ T(13.0), T(14.0), T(15.0), T(16.0) }
    };
    EXPECT_EQ(m.m03, T(4.0));
    EXPECT_EQ(m.m32, T(15.0));
}

TYPED_TEST(Matrix4x4TypedTest, FromMatrix3x3Constructor)
{
    using T = TypeParam;
    const Matrix3x3<T> lin = Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> tr{ T(5.0), T(6.0), T(7.0) };
    const Matrix4x4<T> m{ lin, tr };
    EXPECT_EQ(m.toMatrix3x3(), lin);
    EXPECT_EQ(m.getTranslation(), tr);
    EXPECT_EQ(m.m33, T(1.0));
}

TYPED_TEST(Matrix4x4TypedTest, FromMatrix3x4Constructor)
{
    using T = TypeParam;
    const Matrix3x4<T> affine = Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix4x4<T> m{ affine };
    EXPECT_EQ(m.toMatrix3x4(), affine);
    // clang-format off
    EXPECT_EQ(m.getRow(3), (Vector4<T>{ T(0.0), T(0.0), T(0.0), T(1.0) }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, Zero)
{
    using T = TypeParam;
    EXPECT_EQ(Matrix4x4<T>::zero(), Matrix4x4<T>{});
}

TYPED_TEST(Matrix4x4TypedTest, Identity)
{
    using T = TypeParam;
    EXPECT_EQ(Matrix4x4<T>::identity(), Matrix4x4<T>{ T(1.0) });
}

TYPED_TEST(Matrix4x4TypedTest, FromRows)
{
    using T = TypeParam;
    const Vector4<T> r0{ T(1.0), T(2.0), T(3.0), T(4.0) };
    const Vector4<T> r1{ T(5.0), T(6.0), T(7.0), T(8.0) };
    const Vector4<T> r2{ T(9.0), T(10.0), T(11.0), T(12.0) };
    const Vector4<T> r3{ T(13.0), T(14.0), T(15.0), T(16.0) };
    // clang-format off
    EXPECT_EQ(Matrix4x4<T>::fromRows(r0, r1, r2, r3), (Matrix4x4<T>{ r0, r1, r2, r3 }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, FromColumns)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::fromColumns(
        Vector4<T>{ T(1.0), T(5.0), T(9.0), T(13.0) },
        Vector4<T>{ T(2.0), T(6.0), T(10.0), T(14.0) },
        Vector4<T>{ T(3.0), T(7.0), T(11.0), T(15.0) },
        Vector4<T>{ T(4.0), T(8.0), T(12.0), T(16.0) }
    );
    EXPECT_EQ(m.m03, T(4.0));
    EXPECT_EQ(m.m30, T(13.0));
}

TYPED_TEST(Matrix4x4TypedTest, TranslationScalarsAndVector)
{
    using T = TypeParam;
    const Matrix4x4<T> t1 = Matrix4x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix4x4<T> t2 = Matrix4x4<T>::translation(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    EXPECT_EQ(t1, t2);
    // clang-format off
    EXPECT_EQ(t1.getTranslation(), (Vector3<T>{ T(1.0), T(2.0), T(3.0) }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, ScaleScalarsAndVector)
{
    using T = TypeParam;
    const Matrix4x4<T> s1 = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Matrix4x4<T> s2 = Matrix4x4<T>::scale(Vector3<T>{ T(2.0), T(3.0), T(4.0) });
    EXPECT_EQ(s1, s2);
    // clang-format off
    EXPECT_EQ(s1.diagonal(), (Vector4<T>{ T(2.0), T(3.0), T(4.0), T(1.0) }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, RotationX)
{
    using T = TypeParam;
    const Matrix4x4<T> rx = Matrix4x4<T>::rotationX(Constants<T>::halfPi);
    const Vector3<T> d = rx.transformDirection(Vector3<T>{ T(0.0), T(1.0), T(0.0) });
    EXPECT_NEAR(d.x, T(0.0), this->kEps);
    EXPECT_NEAR(d.y, T(0.0), this->kEps);
    EXPECT_NEAR(d.z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, RotationY)
{
    using T = TypeParam;
    const Matrix4x4<T> ry = Matrix4x4<T>::rotationY(Constants<T>::halfPi);
    const Vector3<T> d = ry.transformDirection(Vector3<T>{ T(0.0), T(0.0), T(1.0) });
    EXPECT_NEAR(d.x, T(1.0), this->kEps);
    EXPECT_NEAR(d.y, T(0.0), this->kEps);
    EXPECT_NEAR(d.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, RotationZ)
{
    using T = TypeParam;
    const Matrix4x4<T> rz = Matrix4x4<T>::rotationZ(Constants<T>::halfPi);
    const Vector3<T> d = rz.transformDirection(Vector3<T>{ T(1.0), T(0.0), T(0.0) });
    EXPECT_NEAR(d.x, T(0.0), this->kEps);
    EXPECT_NEAR(d.y, T(1.0), this->kEps);
    EXPECT_NEAR(d.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, RotationAxis)
{
    using T = TypeParam;
    const Matrix4x4<T> rAxis = Matrix4x4<T>::rotationAxis(Vector3<T>{ T(0.0), T(0.0), T(1.0) }, Constants<T>::halfPi);
    EXPECT_TRUE(rAxis.isNearlyEqual(Matrix4x4<T>::rotationZ(Constants<T>::halfPi), this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, FromQuaternion)
{
    using T = TypeParam;
    const T s = std::sin(Constants<T>::halfPi * T(0.5));
    const T c = std::cos(Constants<T>::halfPi * T(0.5));
    const Matrix4x4<T> rQuat = Matrix4x4<T>::fromQuaternion(T(0.0), T(0.0), s, c);
    EXPECT_TRUE(rQuat.isNearlyEqual(Matrix4x4<T>::rotationZ(Constants<T>::halfPi), this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, Trs)
{
    using T = TypeParam;
    const Matrix4x4<T> trsMat = Matrix4x4<T>::trs(
        Vector3<T>{ T(1.0), T(2.0), T(3.0) },
        Vector3<T>{ T(0.0), T(0.0), T(1.0) },
        Constants<T>::halfPi,
        Vector3<T>{ T(2.0), T(3.0), T(4.0) }
    );
    const Vector3<T> pt = trsMat.transformPoint(Vector3<T>{ T(1.0), T(0.0), T(0.0) });
    EXPECT_NEAR(pt.x, T(1.0), this->kEps);
    EXPECT_NEAR(pt.y, T(4.0), this->kEps);
    EXPECT_NEAR(pt.z, T(3.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, LookAtLH)
{
    using T = TypeParam;
    const Vector3<T> eye{ T(0.0), T(2.0), T(-5.0) };
    const Vector3<T> target{ T(0.0), T(2.0), T(5.0) };
    const Matrix4x4<T> view = Matrix4x4<T>::lookAtLH(eye, target, Vector3<T>{ T(0.0), T(1.0), T(0.0) });
    EXPECT_TRUE(view.transformPoint(eye).equals(Vector3<T>::zero(), this->kEps));
    EXPECT_NEAR(view.transformPoint(target).z, T(10.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, LookAtRH)
{
    using T = TypeParam;
    const Vector3<T> eye{ T(0.0), T(2.0), T(-5.0) };
    const Vector3<T> target{ T(0.0), T(2.0), T(5.0) };
    const Matrix4x4<T> view = Matrix4x4<T>::lookAtRH(eye, target, Vector3<T>{ T(0.0), T(1.0), T(0.0) });
    EXPECT_TRUE(view.transformPoint(eye).equals(Vector3<T>::zero(), this->kEps));
    EXPECT_NEAR(view.transformPoint(target).z, T(-10.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, PerspectiveLH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveLH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ, farZ);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), nearZ }).z, T(0.0), this->kEps);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), farZ }).z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, PerspectiveRH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveRH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ, farZ);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), -nearZ }).z, T(0.0), this->kEps);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), -farZ }).z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, PerspectiveReverseZLH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveReverseZLH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ, farZ);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), nearZ }).z, T(1.0), this->kEps);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), farZ }).z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, PerspectiveReverseZRH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveReverseZRH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ, farZ);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), -nearZ }).z, T(1.0), this->kEps);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), -farZ }).z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, PerspectiveInfiniteReverseZLH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveInfiniteReverseZLH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), nearZ }).z, T(1.0), this->kEps);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), T(100000.0) }).z, nearZ / T(100000.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, PerspectiveInfiniteReverseZRH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveInfiniteReverseZRH(Constants<T>::halfPi, T(16.0 / 9.0), nearZ);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), -nearZ }).z, T(1.0), this->kEps);
    EXPECT_NEAR(p.projectPoint(Vector3<T>{ T(0.0), T(0.0), T(-100000.0) }).z, nearZ / T(100000.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicLH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> o = Matrix4x4<T>::orthographicLH(T(20.0), T(10.0), nearZ, farZ);
    const Vector3<T> n = o.transformPoint(Vector3<T>{ T(10.0), T(5.0), nearZ });
    const Vector3<T> f = o.transformPoint(Vector3<T>{ T(-10.0), T(-5.0), farZ });
    EXPECT_NEAR(n.x, T(1.0), this->kEps);
    EXPECT_NEAR(n.y, T(1.0), this->kEps);
    EXPECT_NEAR(n.z, T(0.0), this->kEps);
    EXPECT_NEAR(f.x, T(-1.0), this->kEps);
    EXPECT_NEAR(f.y, T(-1.0), this->kEps);
    EXPECT_NEAR(f.z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicRH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> o = Matrix4x4<T>::orthographicRH(T(20.0), T(10.0), nearZ, farZ);
    const Vector3<T> n = o.transformPoint(Vector3<T>{ T(10.0), T(5.0), -nearZ });
    const Vector3<T> f = o.transformPoint(Vector3<T>{ T(-10.0), T(-5.0), -farZ });
    EXPECT_NEAR(n.x, T(1.0), this->kEps);
    EXPECT_NEAR(n.y, T(1.0), this->kEps);
    EXPECT_NEAR(n.z, T(0.0), this->kEps);
    EXPECT_NEAR(f.x, T(-1.0), this->kEps);
    EXPECT_NEAR(f.y, T(-1.0), this->kEps);
    EXPECT_NEAR(f.z, T(1.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicReverseZLH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> o = Matrix4x4<T>::orthographicReverseZLH(T(20.0), T(10.0), nearZ, farZ);
    const Vector3<T> n = o.transformPoint(Vector3<T>{ T(10.0), T(5.0), nearZ });
    const Vector3<T> f = o.transformPoint(Vector3<T>{ T(-10.0), T(-5.0), farZ });
    EXPECT_NEAR(n.x, T(1.0), this->kEps);
    EXPECT_NEAR(n.y, T(1.0), this->kEps);
    EXPECT_NEAR(n.z, T(1.0), this->kEps);
    EXPECT_NEAR(f.x, T(-1.0), this->kEps);
    EXPECT_NEAR(f.y, T(-1.0), this->kEps);
    EXPECT_NEAR(f.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicReverseZRH)
{
    using T = TypeParam;
    const T nearZ = T(0.5);
    const T farZ = T(100.0);
    const Matrix4x4<T> o = Matrix4x4<T>::orthographicReverseZRH(T(20.0), T(10.0), nearZ, farZ);
    const Vector3<T> n = o.transformPoint(Vector3<T>{ T(10.0), T(5.0), -nearZ });
    const Vector3<T> f = o.transformPoint(Vector3<T>{ T(-10.0), T(-5.0), -farZ });
    EXPECT_NEAR(n.x, T(1.0), this->kEps);
    EXPECT_NEAR(n.y, T(1.0), this->kEps);
    EXPECT_NEAR(n.z, T(1.0), this->kEps);
    EXPECT_NEAR(f.x, T(-1.0), this->kEps);
    EXPECT_NEAR(f.y, T(-1.0), this->kEps);
    EXPECT_NEAR(f.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicOffCenterReverseZLH)
{
    using T = TypeParam;
    const T nearZ = T(1.0);
    const T farZ = T(9.0);
    const Matrix4x4<T> o = Matrix4x4<T>::orthographicOffCenterReverseZLH(T(2.0), T(6.0), T(-1.0), T(3.0), nearZ, farZ);
    const Vector3<T> minCorner = o.transformPoint(Vector3<T>{ T(2.0), T(-1.0), nearZ });
    const Vector3<T> maxCorner = o.transformPoint(Vector3<T>{ T(6.0), T(3.0), farZ });
    const Vector3<T> center = o.transformPoint(Vector3<T>{ T(4.0), T(1.0), T(5.0) });
    EXPECT_NEAR(minCorner.x, T(-1.0), this->kEps);
    EXPECT_NEAR(minCorner.y, T(-1.0), this->kEps);
    EXPECT_NEAR(minCorner.z, T(1.0), this->kEps);
    EXPECT_NEAR(maxCorner.x, T(1.0), this->kEps);
    EXPECT_NEAR(maxCorner.y, T(1.0), this->kEps);
    EXPECT_NEAR(maxCorner.z, T(0.0), this->kEps);
    EXPECT_NEAR(center.x, T(0.0), this->kEps);
    EXPECT_NEAR(center.y, T(0.0), this->kEps);
    EXPECT_NEAR(center.z, T(0.5), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicOffCenterReverseZRH)
{
    using T = TypeParam;
    const T nearZ = T(1.0);
    const T farZ = T(9.0);
    const Matrix4x4<T> o = Matrix4x4<T>::orthographicOffCenterReverseZRH(T(2.0), T(6.0), T(-1.0), T(3.0), nearZ, farZ);
    const Vector3<T> minCorner = o.transformPoint(Vector3<T>{ T(2.0), T(-1.0), -nearZ });
    const Vector3<T> maxCorner = o.transformPoint(Vector3<T>{ T(6.0), T(3.0), -farZ });
    const Vector3<T> center = o.transformPoint(Vector3<T>{ T(4.0), T(1.0), T(-5.0) });
    EXPECT_NEAR(minCorner.x, T(-1.0), this->kEps);
    EXPECT_NEAR(minCorner.y, T(-1.0), this->kEps);
    EXPECT_NEAR(minCorner.z, T(1.0), this->kEps);
    EXPECT_NEAR(maxCorner.x, T(1.0), this->kEps);
    EXPECT_NEAR(maxCorner.y, T(1.0), this->kEps);
    EXPECT_NEAR(maxCorner.z, T(0.0), this->kEps);
    EXPECT_NEAR(center.x, T(0.0), this->kEps);
    EXPECT_NEAR(center.y, T(0.0), this->kEps);
    EXPECT_NEAR(center.z, T(0.5), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, OrthographicReverseZIsTheSymmetricOffCenterCase)
{
    using T = TypeParam;
    EXPECT_TRUE(
        Matrix4x4<T>::orthographicReverseZLH(T(8.0), T(4.0), T(0.1), T(50.0))
            .isNearlyEqual(
                Matrix4x4<T>::orthographicOffCenterReverseZLH(T(-4.0), T(4.0), T(-2.0), T(2.0), T(0.1), T(50.0)),
                this->kEps
            )
    );
    EXPECT_TRUE(
        Matrix4x4<T>::orthographicReverseZRH(T(8.0), T(4.0), T(0.1), T(50.0))
            .isNearlyEqual(
                Matrix4x4<T>::orthographicOffCenterReverseZRH(T(-4.0), T(4.0), T(-2.0), T(2.0), T(0.1), T(50.0)),
                this->kEps
            )
    );
}

/// @brief The Reverse-Z orthographic projections feed `Frustum::fromViewProjection` (row-vector SIMD convention, hence
///        the transpose): near and far planes must keep the volume between them on their inward side.
TEST(Matrix4x4Test, OrthographicReverseZBuildsAFrustumWithInwardNearAndFarPlanes)
{
    constexpr gp::Float32 kNear = 1.0f;
    constexpr gp::Float32 kFar = 9.0f;
    constexpr gp::Float32 kStep = 0.01f;

    const Frustum lh =
        Frustum::fromViewProjection(Matrix4x4F::orthographicReverseZLH(4.0f, 4.0f, kNear, kFar).transposed().toSimd());
    EXPECT_GT(lh.getPlane(FrustumPlane::Near).signedDistance(Vector3F{ 0.0f, 0.0f, kNear + kStep }), 0.0f);
    EXPECT_LT(lh.getPlane(FrustumPlane::Near).signedDistance(Vector3F{ 0.0f, 0.0f, kNear - kStep }), 0.0f);
    EXPECT_GT(lh.getPlane(FrustumPlane::Far).signedDistance(Vector3F{ 0.0f, 0.0f, kFar - kStep }), 0.0f);
    EXPECT_LT(lh.getPlane(FrustumPlane::Far).signedDistance(Vector3F{ 0.0f, 0.0f, kFar + kStep }), 0.0f);

    const Frustum rh =
        Frustum::fromViewProjection(Matrix4x4F::orthographicReverseZRH(4.0f, 4.0f, kNear, kFar).transposed().toSimd());
    EXPECT_GT(rh.getPlane(FrustumPlane::Near).signedDistance(Vector3F{ 0.0f, 0.0f, -(kNear + kStep) }), 0.0f);
    EXPECT_LT(rh.getPlane(FrustumPlane::Near).signedDistance(Vector3F{ 0.0f, 0.0f, -(kNear - kStep) }), 0.0f);
    EXPECT_GT(rh.getPlane(FrustumPlane::Far).signedDistance(Vector3F{ 0.0f, 0.0f, -(kFar - kStep) }), 0.0f);
    EXPECT_LT(rh.getPlane(FrustumPlane::Far).signedDistance(Vector3F{ 0.0f, 0.0f, -(kFar + kStep) }), 0.0f);
}

TYPED_TEST(Matrix4x4TypedTest, DataPointer)
{
    using T = TypeParam;
    Matrix4x4<T> m = Matrix4x4<T>::identity();
    m.data()[5] = T(9.0);
    const Matrix4x4<T>& cm = m;
    EXPECT_EQ(cm.data()[5], T(9.0));
}

TYPED_TEST(Matrix4x4TypedTest, ElementAccessOperator)
{
    using T = TypeParam;
    Matrix4x4<T> m = Matrix4x4<T>::identity();
    m(3, 2) = T(88.0);
    const Matrix4x4<T>& cm = m;
    EXPECT_EQ(cm(3, 2), T(88.0));
}

TYPED_TEST(Matrix4x4TypedTest, GetAndSetRow)
{
    using T = TypeParam;
    Matrix4x4<T> m = Matrix4x4<T>::zero();
    for (gp::USize r = 0; r < 4; ++r)
    {
        const Vector4<T> row{ T(r * 4 + 1), T(r * 4 + 2), T(r * 4 + 3), T(r * 4 + 4) };
        m.setRow(r, row);
        EXPECT_EQ(m.getRow(r), row);
    }
}

TYPED_TEST(Matrix4x4TypedTest, GetAndSetColumn)
{
    using T = TypeParam;
    Matrix4x4<T> m = Matrix4x4<T>::zero();
    for (gp::USize c = 0; c < 4; ++c)
    {
        const Vector4<T> col{ T(c * 4 + 1), T(c * 4 + 2), T(c * 4 + 3), T(c * 4 + 4) };
        m.setColumn(c, col);
        EXPECT_EQ(m.getColumn(c), col);
    }
}

TYPED_TEST(Matrix4x4TypedTest, Diagonal)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    // clang-format off
    EXPECT_EQ(m.diagonal(), (Vector4<T>{ T(2.0), T(3.0), T(4.0), T(1.0) }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, Trace)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    EXPECT_NEAR(m.trace(), T(10.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, ToMatrix3x3)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    EXPECT_EQ(m.toMatrix3x3(), Matrix3x3<T>::scale(T(2.0), T(3.0), T(4.0)));
}

TYPED_TEST(Matrix4x4TypedTest, ToMatrix3x4)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::translation(T(1.0), T(2.0), T(3.0));
    EXPECT_EQ(m.toMatrix3x4(), Matrix3x4<T>::translation(T(1.0), T(2.0), T(3.0)));
}

TYPED_TEST(Matrix4x4TypedTest, GetAndSetTranslation)
{
    using T = TypeParam;
    Matrix4x4<T> m = Matrix4x4<T>::identity();
    m.setTranslation(Vector3<T>{ T(-7.0), T(-8.0), T(-9.0) });
    // clang-format off
    EXPECT_EQ(m.getTranslation(), (Vector3<T>{ T(-7.0), T(-8.0), T(-9.0) }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, Transposed)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix4x4<T> t = m.transposed();
    EXPECT_EQ(t.m30, T(1.0));
    EXPECT_EQ(t.m31, T(2.0));
    EXPECT_EQ(t.m32, T(3.0));
    EXPECT_EQ(t.transposed(), m);
}

TYPED_TEST(Matrix4x4TypedTest, TransposeInPlace)
{
    using T = TypeParam;
    Matrix4x4<T> m = Matrix4x4<T>::translation(T(1.0), T(2.0), T(3.0));
    m.transpose();
    EXPECT_EQ(m.m30, T(1.0));
    EXPECT_EQ(m.m31, T(2.0));
    EXPECT_EQ(m.m32, T(3.0));
}

TYPED_TEST(Matrix4x4TypedTest, Determinant)
{
    using T = TypeParam;
    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    const Matrix4x4<T> b{ T(1.0),  T(0.0), T(2.0), T(-1.0), T(0.5),  T(2.0),  T(-1.0), T(0.0),
                          T(-1.0), T(1.0), T(3.0), T(0.5),  T(0.25), T(-0.5), T(1.0),  T(2.0) };
    EXPECT_NEAR((a * b).determinant(), a.determinant() * b.determinant(), this->kEps * T(50.0));
}

TYPED_TEST(Matrix4x4TypedTest, Adjugate)
{
    using T = TypeParam;
    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    EXPECT_TRUE((a * a.adjugate()).isNearlyEqual(Matrix4x4<T>{ a.determinant() }, this->kEps * T(50.0)));
}

TYPED_TEST(Matrix4x4TypedTest, Inversed)
{
    using T = TypeParam;
    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    EXPECT_TRUE((a * a.inversed()).isIdentity(this->kEps));
    EXPECT_TRUE((a.inversed() * a).isIdentity(this->kEps));

    const Matrix4x4<T> singular{ T(1.0), T(2.0), T(3.0), T(4.0), T(2.0), T(4.0), T(6.0), T(8.0),
                                 T(0.0), T(1.0), T(0.0), T(1.0), T(0.0), T(0.0), T(1.0), T(0.0) };
    const Matrix4x4<T> fallback{ T(7.0) };
    EXPECT_EQ(singular.inversed(fallback), fallback);
    EXPECT_TRUE(singular.inversed().isIdentity(this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, TryInverse)
{
    using T = TypeParam;
    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    Matrix4x4<T> out{};
    EXPECT_TRUE(a.tryInverse(out));
    EXPECT_TRUE((a * out).isIdentity(this->kEps));

    const Matrix4x4<T> singular{ T(1.0), T(2.0), T(3.0), T(4.0), T(2.0), T(4.0), T(6.0), T(8.0),
                                 T(0.0), T(1.0), T(0.0), T(1.0), T(0.0), T(0.0), T(1.0), T(0.0) };
    const Matrix4x4<T> sentinel{ T(7.0) };
    out = sentinel;
    EXPECT_FALSE(singular.tryInverse(out));
    EXPECT_EQ(out, sentinel);
}

TYPED_TEST(Matrix4x4TypedTest, TransformVector)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::translation(T(10.0), T(20.0), T(30.0));
    const Vector4<T> out = m.transformVector(Vector4<T>{ T(1.0), T(2.0), T(3.0), T(1.0) });
    EXPECT_TRUE(out.equals(Vector4<T>{ T(11.0), T(22.0), T(33.0), T(1.0) }, this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, TransformPoint)
{
    using T = TypeParam;
    const Matrix4x4<T> m =
        Matrix4x4<T>::translation(T(10.0), T(20.0), T(30.0)) * Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> pt = m.transformPoint(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    EXPECT_TRUE(pt.equals(Vector3<T>{ T(12.0), T(26.0), T(42.0) }, this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, ProjectPoint)
{
    using T = TypeParam;
    const Matrix4x4<T> p = Matrix4x4<T>::perspectiveLH(Constants<T>::halfPi, T(1.0), T(1.0), T(10.0));
    const Vector3<T> ndc = p.projectPoint(Vector3<T>{ T(0.0), T(0.0), T(1.0) });
    EXPECT_NEAR(ndc.x, T(0.0), this->kEps);
    EXPECT_NEAR(ndc.y, T(0.0), this->kEps);
    EXPECT_NEAR(ndc.z, T(0.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, TransformDirection)
{
    using T = TypeParam;
    const Matrix4x4<T> m =
        Matrix4x4<T>::translation(T(10.0), T(20.0), T(30.0)) * Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    const Vector3<T> dir = m.transformDirection(Vector3<T>{ T(1.0), T(2.0), T(3.0) });
    EXPECT_TRUE(dir.equals(Vector3<T>{ T(2.0), T(6.0), T(12.0) }, this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, IsNearlyEqual)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::identity();
    Matrix4x4<T> close = a;
    close.m23 = T(1e-6);
    EXPECT_TRUE(a.isNearlyEqual(close, T(1e-5)));
    EXPECT_FALSE(a.isNearlyEqual(Matrix4x4<T>::zero(), T(1e-5)));
}

TYPED_TEST(Matrix4x4TypedTest, IsIdentity)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix4x4<T>::identity().isIdentity(this->kEps));
    EXPECT_FALSE(Matrix4x4<T>::zero().isIdentity(this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, IsFinite)
{
    using T = TypeParam;
    EXPECT_TRUE(Matrix4x4<T>::identity().isFinite());
    Matrix4x4<T> nanM = Matrix4x4<T>::identity();
    nanM.m30 = gp::NumericLimits<T>::quietNaN();
    EXPECT_FALSE(nanM.isFinite());
    Matrix4x4<T> infM = Matrix4x4<T>::identity();
    infM.m13 = gp::NumericLimits<T>::infinity();
    EXPECT_FALSE(infM.isFinite());
}

TYPED_TEST(Matrix4x4TypedTest, ToSimdAndFromSimd)
{
    using T = TypeParam;
    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    EXPECT_TRUE(Matrix4x4<T>::fromSimd(a.toSimd()).isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, UnaryPlusAndMinus)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::translation(T(1.0), T(-2.0), T(3.0));
    EXPECT_EQ(+a, a);
    EXPECT_TRUE((a + (-a)).isNearlyEqual(Matrix4x4<T>::zero(), this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, AdditionAndCompoundAdd)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::identity();
    const Matrix4x4<T> b = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    Matrix4x4<T> acc = a;
    acc += b;
    EXPECT_TRUE(acc.isNearlyEqual(a + b, this->kEps));
    EXPECT_NEAR((a + b).m00, T(3.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, SubtractionAndCompoundSub)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::identity();
    const Matrix4x4<T> b = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    Matrix4x4<T> acc = a + b;
    acc -= b;
    EXPECT_TRUE(acc.isNearlyEqual(a, this->kEps));
    EXPECT_TRUE(((a + b) - b).isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, MatrixMultiplyAndCompoundMul)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::translation(T(1.0), T(2.0), T(3.0));
    const Matrix4x4<T> b = Matrix4x4<T>::scale(T(2.0), T(3.0), T(4.0));
    Matrix4x4<T> acc = a;
    acc *= b;
    EXPECT_TRUE(acc.isNearlyEqual(a * b, this->kEps));
    // clang-format off
    EXPECT_EQ((a * b).getTranslation(), (Vector3<T>{ T(1.0), T(2.0), T(3.0) }));
    // clang-format on
}

TYPED_TEST(Matrix4x4TypedTest, ScalarMultiplyDivideAndCompounds)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::translation(T(1.0), T(2.0), T(3.0));
    EXPECT_TRUE((a * T(2.5)).isNearlyEqual(T(2.5) * a, this->kEps));
    EXPECT_TRUE(((a * T(4.0)) / T(4.0)).isNearlyEqual(a, this->kEps));
    Matrix4x4<T> acc = a;
    acc *= T(3.0);
    acc /= T(3.0);
    EXPECT_TRUE(acc.isNearlyEqual(a, this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, Vector4MultiplyOperator)
{
    using T = TypeParam;
    const Matrix4x4<T> a{ T(2.0), T(1.0),  T(0.0), T(0.5), T(-1.0), T(3.0), T(2.0),  T(-0.25),
                          T(0.5), T(-2.0), T(4.0), T(1.0), T(1.0),  T(2.0), T(-1.0), T(3.0) };
    const Vector4<T> v{ T(1.0), T(-2.0), T(3.0), T(0.5) };
    EXPECT_TRUE((a * v).equals(a.transformVector(v), this->kEps));
}

TYPED_TEST(Matrix4x4TypedTest, EqualityAndInequalityOperators)
{
    using T = TypeParam;
    const Matrix4x4<T> a = Matrix4x4<T>::identity();
    const Matrix4x4<T> b = Matrix4x4<T>::zero();
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == b);
    EXPECT_TRUE(a != b);
}

TYPED_TEST(Matrix4x4TypedTest, GetScale)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::trs(
        Vector3<T>{ T(1.0), T(2.0), T(3.0) },
        Vector3<T>{ T(1.0), T(0.0), T(1.0) }.getSafeNormal(),
        T(0.6),
        Vector3<T>{ T(2.0), T(3.0), T(4.0) }
    );
    const Vector3<T> s = m.getScale();
    EXPECT_NEAR(s.x, T(2.0), this->kEps);
    EXPECT_NEAR(s.y, T(3.0), this->kEps);
    EXPECT_NEAR(s.z, T(4.0), this->kEps);
}

TYPED_TEST(Matrix4x4TypedTest, InversedAffine)
{
    using T = TypeParam;
    const Matrix4x4<T> m = Matrix4x4<T>::trs(
        Vector3<T>{ T(10.0), T(-4.0), T(7.5) },
        Vector3<T>{ T(0.0), T(1.0), T(1.0) }.getSafeNormal(),
        T(0.9),
        Vector3<T>{ T(2.0), T(0.5), T(3.0) }
    );
    const Matrix4x4<T> inv = m.inversedAffine();
    EXPECT_TRUE((m * inv).isIdentity(this->kEps));
    EXPECT_TRUE((inv * m).isIdentity(this->kEps));

    const Matrix4x4<T> singular = Matrix4x4<T>::scale(T(0.0), T(1.0), T(1.0));
    const Matrix4x4<T> fallback = Matrix4x4<T>::translation(T(5.0), T(6.0), T(7.0));
    EXPECT_EQ(singular.inversedAffine(fallback), fallback);
}

TYPED_TEST(Matrix4x4TypedTest, InversedRigid)
{
    using T = TypeParam;
    const Matrix4x4<T> view = Matrix4x4<T>::lookAtLH(
        Vector3<T>{ T(3.0), T(4.0), T(-5.0) },
        Vector3<T>{ T(0.0), T(1.0), T(2.0) },
        Vector3<T>{ T(0.0), T(1.0), T(0.0) }
    );
    const Matrix4x4<T> inv = view.inversedRigid();
    EXPECT_TRUE((view * inv).isIdentity(this->kEps));
    EXPECT_TRUE((inv * view).isIdentity(this->kEps));
}

}   // namespace gp::math::tests
