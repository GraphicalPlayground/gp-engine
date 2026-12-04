// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/geometry/primitives/Sphere.hpp"
#include "maths/simd/Simd.hpp"
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

constexpr Float32 kEps = 1.0e-5f;

void expectVectorNear(const Vector3<Float32>& actual, const Vector3<Float32>& expected)
{
    EXPECT_NEAR(actual.x, expected.x, kEps);
    EXPECT_NEAR(actual.y, expected.y, kEps);
    EXPECT_NEAR(actual.z, expected.z, kEps);
}

}   // namespace

TEST(SphereTest, DefaultIsEmpty)
{
    const Sphere sphere;

    EXPECT_TRUE(sphere.isEmpty());
    EXPECT_FALSE(sphere.contains(Vector3<Float32>{ 0.0f }));
}

TEST(SphereTest, FromAabbCircumscribesBox)
{
    const Aabb box = Aabb::fromCenterExtent(Vector3<Float32>{ 1.0f, 2.0f, 3.0f }, Vector3<Float32>{ 1.0f, 2.0f, 2.0f });
    const Sphere sphere = Sphere::fromAabb(box);

    expectVectorNear(sphere.center, Vector3<Float32>{ 1.0f, 2.0f, 3.0f });
    EXPECT_NEAR(sphere.radius, 3.0f, kEps);
    EXPECT_TRUE(sphere.contains(box.min));
    EXPECT_TRUE(sphere.contains(box.max));
}

TEST(SphereTest, FromEmptyAabbIsEmpty)
{
    EXPECT_TRUE(Sphere::fromAabb(Aabb{}).isEmpty());
}

TEST(SphereTest, MergeDisjointSpheresSpansBoth)
{
    Sphere sphere{ Vector3<Float32>{ 0.0f }, 1.0f };
    sphere.merge(
        Sphere{
          Vector3<Float32>{ 4.0f, 0.0f, 0.0f },
          1.0f
    }
    );

    expectVectorNear(sphere.center, Vector3<Float32>{ 2.0f, 0.0f, 0.0f });
    EXPECT_NEAR(sphere.radius, 3.0f, kEps);
}

TEST(SphereTest, MergeKeepsEnclosingSphere)
{
    Sphere outer{ Vector3<Float32>{ 0.0f }, 5.0f };
    outer.merge(
        Sphere{
          Vector3<Float32>{ 1.0f, 0.0f, 0.0f },
          1.0f
    }
    );

    expectVectorNear(outer.center, Vector3<Float32>{ 0.0f });
    EXPECT_FLOAT_EQ(outer.radius, 5.0f);

    Sphere inner{
        Vector3<Float32>{ 1.0f, 0.0f, 0.0f },
        1.0f
    };
    inner.merge(Sphere{ Vector3<Float32>{ 0.0f }, 5.0f });

    expectVectorNear(inner.center, Vector3<Float32>{ 0.0f });
    EXPECT_FLOAT_EQ(inner.radius, 5.0f);
}

TEST(SphereTest, MergeWithEmptyOperands)
{
    Sphere sphere;
    sphere.merge(Sphere{ Vector3<Float32>{ 1.0f }, 2.0f });

    expectVectorNear(sphere.center, Vector3<Float32>{ 1.0f });
    EXPECT_FLOAT_EQ(sphere.radius, 2.0f);

    sphere.merge(Sphere{});

    EXPECT_FLOAT_EQ(sphere.radius, 2.0f);
}

TEST(SphereTest, TransformScalesRadiusByLargestAxis)
{
    const Sphere sphere{
        Vector3<Float32>{ 1.0f, 0.0f, 0.0f },
        2.0f
    };
    const simd::Matrix3x4F transform = simd::matrixFromQuatTranslationScale(
        simd::quatIdentityF(), simd::vectorSet(0.0f, 5.0f, 0.0f, 0.0f), simd::vectorSet(2.0f, 1.0f, 3.0f, 0.0f)
    );

    const Sphere result = sphere.transform(transform);

    expectVectorNear(result.center, Vector3<Float32>{ 2.0f, 5.0f, 0.0f });
    EXPECT_NEAR(result.radius, 6.0f, kEps);
}

TEST(SphereTest, TransformKeepsEmptySphereEmpty)
{
    EXPECT_TRUE(Sphere{}.transform(simd::matrixIdentity()).isEmpty());
}

}   // namespace gp::math::tests
