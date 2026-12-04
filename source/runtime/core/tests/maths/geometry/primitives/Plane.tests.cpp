// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/geometry/primitives/Plane.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

constexpr Float32 kEps = 1.0e-5f;

constexpr bool testConstexprSignedDistance()
{
    const Plane plane =
        Plane::fromPointNormal(Vector3<Float32>{ 0.0f, 2.0f, 0.0f }, Vector3<Float32>{ 0.0f, 1.0f, 0.0f });
    return plane.signedDistance(Vector3<Float32>{ 5.0f, 7.0f, -3.0f }) == 5.0f;
}

static_assert(testConstexprSignedDistance(), "Plane signed distance must be usable in constant expressions.");

}   // namespace

TEST(PlaneTest, FromPointNormalSignedDistance)
{
    const Plane plane =
        Plane::fromPointNormal(Vector3<Float32>{ 0.0f, 0.0f, 3.0f }, Vector3<Float32>{ 0.0f, 0.0f, 1.0f });

    EXPECT_FLOAT_EQ(plane.distance, -3.0f);
    EXPECT_FLOAT_EQ(plane.signedDistance(Vector3<Float32>{ 1.0f, 2.0f, 3.0f }), 0.0f);
    EXPECT_FLOAT_EQ(plane.signedDistance(Vector3<Float32>{ 0.0f, 0.0f, 5.0f }), 2.0f);
    EXPECT_FLOAT_EQ(plane.signedDistance(Vector3<Float32>{ 0.0f, 0.0f, 0.0f }), -3.0f);
}

TEST(PlaneTest, FromCoefficientsNormalizes)
{
    // 3x + 4y - 10 = 0 is the plane at distance 2 from the origin along (0.6, 0.8, 0).
    const Plane plane = Plane::fromCoefficients(3.0f, 4.0f, 0.0f, -10.0f);

    EXPECT_NEAR(plane.normal.x, 0.6f, kEps);
    EXPECT_NEAR(plane.normal.y, 0.8f, kEps);
    EXPECT_NEAR(plane.normal.z, 0.0f, kEps);
    EXPECT_NEAR(plane.distance, -2.0f, kEps);
    EXPECT_NEAR(plane.signedDistance(Vector3<Float32>{ 0.0f }), -2.0f, kEps);
}

TEST(PlaneTest, DegenerateCoefficientsYieldZeroPlane)
{
    const Plane plane = Plane::fromCoefficients(0.0f, 0.0f, 0.0f, 1.0f);

    EXPECT_FLOAT_EQ(plane.normal.lengthSquared(), 0.0f);
    EXPECT_FLOAT_EQ(plane.signedDistance(Vector3<Float32>{ -100.0f, 3.0f, 7.0f }), 0.0f);
}

}   // namespace gp::math::tests
