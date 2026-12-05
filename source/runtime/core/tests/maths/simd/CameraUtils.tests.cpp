// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/Simd.hpp"
#include <gtest/gtest.h>

namespace gp::simd::tests
{

namespace
{

template <typename InScalarType>
struct CameraTraits;

template <>
struct CameraTraits<gp::Float32>
{
    using Scalar = gp::Float32;
    using Vector = Vector4F;
    using Mat3x4 = Matrix3x4F;
    using Mat4 = Matrix4x4F;
    static constexpr gp::Float32 kEps = 1.0e-4f;
};

template <>
struct CameraTraits<gp::Float64>
{
    using Scalar = gp::Float64;
    using Vector = Vector4D;
    using Mat3x4 = Matrix3x4D;
    using Mat4 = Matrix4x4D;
    static constexpr gp::Float64 kEps = 1.0e-10;
};

template <typename InScalarType>
class CameraUtilsTypedTest : public ::testing::Test
{};

using CameraScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(CameraUtilsTypedTest, CameraScalarTypes);

}   // namespace

TYPED_TEST(CameraUtilsTypedTest, LookAtAndViewInverse)
{
    using Traits = CameraTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Mat3x4 = typename Traits::Mat3x4;

    const Vector eye = vectorSet(Scalar(3.0), Scalar(4.0), Scalar(-10.0), Scalar(0.0));
    const Vector target = vectorSet(Scalar(1.0), Scalar(2.0), Scalar(5.0), Scalar(0.0));
    const Vector up = vectorSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(0.0));

    const Mat3x4 camToWorld = matrixLookAt(eye, target, up);
    const Mat3x4 worldToView = viewLookAt(eye, target, up);

    const Mat3x4 id = matrixIdentity();
    EXPECT_TRUE(matrixNearEqual(matrixMul(camToWorld, worldToView), id, Traits::kEps));
    EXPECT_TRUE(matrixNearEqual(matrixMul(worldToView, camToWorld), id, Traits::kEps));

    // Eye maps to view-space origin [0, 0, 0].
    const Vector eyeInView = matrixMulPoint3(eye, worldToView);
    EXPECT_TRUE(
        vectorAllNearEqual3(eyeInView, vectorSet(Scalar(0.0), Scalar(0.0), Scalar(0.0), Scalar(0.0)), Traits::kEps)
    );

    // Target lies along +Z in view space.
    const Vector targetInView = matrixMulPoint3(target, worldToView);
    EXPECT_NEAR(vectorGetX(targetInView), Scalar(0.0), Traits::kEps);
    EXPECT_NEAR(vectorGetY(targetInView), Scalar(0.0), Traits::kEps);
    EXPECT_GT(vectorGetZ(targetInView), Scalar(0.0));
}

TYPED_TEST(CameraUtilsTypedTest, PerspectiveAndOrthographicClipSpaceZ01)
{
    using Traits = CameraTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Mat4 = typename Traits::Mat4;

    const Scalar nearZ = Scalar(0.5);
    const Scalar farZ = Scalar(100.0);

    // Perspective FoV (Reverse-Z): near plane -> NDC z = 1, far plane -> NDC z = 0.
    const Mat4 persp = projPerspectiveFov(constants::kHalfPi<Scalar>, Scalar(16.0 / 9.0), nearZ, farZ);
    const Vector nearClip = matrixMulVector4(vectorSet(Scalar(0.0), Scalar(0.0), nearZ, Scalar(1.0)), persp);
    const Vector farClip = matrixMulVector4(vectorSet(Scalar(0.0), Scalar(0.0), farZ, Scalar(1.0)), persp);
    EXPECT_NEAR(vectorGetZ(nearClip) / vectorGetW(nearClip), Scalar(1.0), Traits::kEps);
    EXPECT_NEAR(vectorGetZ(farClip) / vectorGetW(farClip), Scalar(0.0), Traits::kEps);

    // Orthographic (Reverse-Z): near -> z = 1, far -> z = 0, (w/2, h/2) -> (1, 1).
    const Mat4 ortho = projOrthographic(Scalar(20.0), Scalar(10.0), nearZ, farZ);
    const Vector orthoNear = matrixMulVector4(vectorSet(Scalar(10.0), Scalar(5.0), nearZ, Scalar(1.0)), ortho);
    const Vector orthoFar = matrixMulVector4(vectorSet(Scalar(-10.0), Scalar(-5.0), farZ, Scalar(1.0)), ortho);
    EXPECT_NEAR(vectorGetX(orthoNear), Scalar(1.0), Traits::kEps);
    EXPECT_NEAR(vectorGetY(orthoNear), Scalar(1.0), Traits::kEps);
    EXPECT_NEAR(vectorGetZ(orthoNear), Scalar(1.0), Traits::kEps);
    EXPECT_NEAR(vectorGetX(orthoFar), Scalar(-1.0), Traits::kEps);
    EXPECT_NEAR(vectorGetY(orthoFar), Scalar(-1.0), Traits::kEps);
    EXPECT_NEAR(vectorGetZ(orthoFar), Scalar(0.0), Traits::kEps);
}

}   // namespace gp::simd::tests
