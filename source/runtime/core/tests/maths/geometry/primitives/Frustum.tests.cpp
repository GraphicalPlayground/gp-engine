// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/geometry/primitives/Frustum.hpp"
#include "maths/simd/Simd.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

constexpr Float32 kEps = 1.0e-4f;
constexpr Float32 kNear = 1.0f;
constexpr Float32 kFar = 100.0f;

/// @brief View-space frustum with a 90 degree vertical FoV and square aspect, so the side planes are `|x| = z`.
Frustum makeViewSpaceFrustum()
{
    return Frustum::fromViewProjection(simd::projPerspectiveFov(Constants<Float32>::halfPi, 1.0f, kNear, kFar));
}

bool isPointInside(const Frustum& frustum, const Vector3<Float32>& point)
{
    return frustum.intersects(Sphere{ point, 0.0f });
}

}   // namespace

TEST(FrustumTest, ExtractsNormalizedInwardPlanes)
{
    const Frustum frustum = makeViewSpaceFrustum();
    const Float32 invSqrt2 = Constants<Float32>::invSqrt2;

    const Plane& left = frustum.getPlane(FrustumPlane::Left);
    EXPECT_NEAR(left.normal.x, invSqrt2, kEps);
    EXPECT_NEAR(left.normal.z, invSqrt2, kEps);
    EXPECT_NEAR(left.distance, 0.0f, kEps);

    const Plane& top = frustum.getPlane(FrustumPlane::Top);
    EXPECT_NEAR(top.normal.y, -invSqrt2, kEps);
    EXPECT_NEAR(top.normal.z, invSqrt2, kEps);

    const Plane& nearPlane = frustum.getPlane(FrustumPlane::Near);
    EXPECT_NEAR(nearPlane.normal.z, 1.0f, kEps);
    EXPECT_NEAR(nearPlane.distance, -kNear, kEps);

    const Plane& farPlane = frustum.getPlane(FrustumPlane::Far);
    EXPECT_NEAR(farPlane.normal.z, -1.0f, kEps);
    EXPECT_NEAR(farPlane.distance, kFar, 1.0e-2f);

    for (const Plane& plane: frustum.planes)
    {
        EXPECT_NEAR(plane.normal.length(), 1.0f, kEps);
    }
}

TEST(FrustumTest, ClassifiesPointsAgainstEveryPlane)
{
    const Frustum frustum = makeViewSpaceFrustum();

    EXPECT_TRUE(isPointInside(frustum, Vector3<Float32>{ 0.0f, 0.0f, 10.0f }));
    EXPECT_TRUE(isPointInside(frustum, Vector3<Float32>{ 9.0f, -9.0f, 10.0f }));
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 0.0f, 0.0f, 0.5f }));      // Before near.
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 0.0f, 0.0f, 101.0f }));    // Beyond far.
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ -11.0f, 0.0f, 10.0f }));   // Left.
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 11.0f, 0.0f, 10.0f }));    // Right.
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 0.0f, -11.0f, 10.0f }));   // Bottom.
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 0.0f, 11.0f, 10.0f }));    // Top.
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 0.0f, 0.0f, -10.0f }));    // Behind the camera.
}

TEST(FrustumTest, SphereStraddlingPlaneIntersects)
{
    const Frustum frustum = makeViewSpaceFrustum();

    // Center 1 unit outside the right plane (distance = (10 - 11.414) / sqrt(2) = -1).
    const Vector3<Float32> center{ 10.0f + Constants<Float32>::sqrt2, 0.0f, 10.0f };

    EXPECT_TRUE(frustum.intersects(Sphere{ center, 1.5f }));
    EXPECT_FALSE(frustum.intersects(Sphere{ center, 0.5f }));
    EXPECT_FALSE(frustum.intersects(Sphere{}));
}

TEST(FrustumTest, AabbIntersection)
{
    const Frustum frustum = makeViewSpaceFrustum();

    EXPECT_TRUE(
        frustum.intersects(Aabb::fromCenterExtent(Vector3<Float32>{ 0.0f, 0.0f, 50.0f }, Vector3<Float32>{ 1.0f }))
    );
    // Straddles the far plane.
    EXPECT_TRUE(
        frustum.intersects(Aabb::fromCenterExtent(Vector3<Float32>{ 0.0f, 0.0f, 100.5f }, Vector3<Float32>{ 1.0f }))
    );
    // Fully behind the far plane.
    EXPECT_FALSE(
        frustum.intersects(Aabb::fromCenterExtent(Vector3<Float32>{ 0.0f, 0.0f, 103.0f }, Vector3<Float32>{ 1.0f }))
    );
    // Fully left of the frustum.
    EXPECT_FALSE(
        frustum.intersects(Aabb::fromCenterExtent(Vector3<Float32>{ -20.0f, 0.0f, 10.0f }, Vector3<Float32>{ 2.0f }))
    );
    EXPECT_FALSE(frustum.intersects(Aabb{}));
}

TEST(FrustumTest, WorldSpaceFrustumFromViewProjection)
{
    // Camera at z = -10 looking down +Z: world origin sits 10 units in front of it.
    const simd::Matrix4x4F view = simd::matrixCast(
        simd::viewLookTo(
            simd::vectorSet(0.0f, 0.0f, -10.0f, 0.0f),
            simd::vectorSet(0.0f, 0.0f, 1.0f, 0.0f),
            simd::vectorSet(0.0f, 1.0f, 0.0f, 0.0f)
        )
    );
    const simd::Matrix4x4F projection = simd::projPerspectiveFov(Constants<Float32>::halfPi, 1.0f, kNear, kFar);
    const Frustum frustum = Frustum::fromViewProjection(simd::matrixMul(view, projection));

    EXPECT_TRUE(isPointInside(frustum, Vector3<Float32>{ 0.0f }));
    EXPECT_TRUE(isPointInside(frustum, Vector3<Float32>{ 9.0f, 0.0f, 0.0f }));
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 11.0f, 0.0f, 0.0f }));
    EXPECT_FALSE(isPointInside(frustum, Vector3<Float32>{ 0.0f, 0.0f, -10.5f }));
    EXPECT_NEAR(frustum.getPlane(FrustumPlane::Near).signedDistance(Vector3<Float32>{ 0.0f }), 9.0f, kEps);
}

}   // namespace gp::math::tests
