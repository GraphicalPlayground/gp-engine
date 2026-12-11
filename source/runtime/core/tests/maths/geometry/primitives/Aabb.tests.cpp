// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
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

constexpr bool testConstexprMerge()
{
    Aabb box;
    box.merge(Vector3<Float32>{ 1.0f, 2.0f, 3.0f });
    box.merge(Vector3<Float32>{ -1.0f, 0.0f, 5.0f });
    return !box.isEmpty() && box.min.x == -1.0f && box.max.z == 5.0f && box.getCenter().y == 1.0f;
}

static_assert(testConstexprMerge(), "Aabb merge must be usable in constant expressions.");

}   // namespace

TEST(AabbTest, DefaultIsEmpty)
{
    const Aabb box;

    EXPECT_TRUE(box.isEmpty());
    EXPECT_FALSE(box.contains(Vector3<Float32>{ 0.0f }));
}

TEST(AabbTest, MergePointsGrowsToTightBounds)
{
    Aabb box;
    box.merge(Vector3<Float32>{ 1.0f, -2.0f, 3.0f });

    EXPECT_FALSE(box.isEmpty());
    expectVectorNear(box.min, Vector3<Float32>{ 1.0f, -2.0f, 3.0f });
    expectVectorNear(box.max, Vector3<Float32>{ 1.0f, -2.0f, 3.0f });

    box.merge(Vector3<Float32>{ -1.0f, 4.0f, 0.0f });

    expectVectorNear(box.min, Vector3<Float32>{ -1.0f, -2.0f, 0.0f });
    expectVectorNear(box.max, Vector3<Float32>{ 1.0f, 4.0f, 3.0f });
    expectVectorNear(box.getCenter(), Vector3<Float32>{ 0.0f, 1.0f, 1.5f });
    expectVectorNear(box.getExtent(), Vector3<Float32>{ 1.0f, 3.0f, 1.5f });
}

TEST(AabbTest, MergeBoxIgnoresEmptyBox)
{
    Aabb box = Aabb::fromCenterExtent(Vector3<Float32>{ 0.0f }, Vector3<Float32>{ 1.0f });
    box.merge(Aabb{});

    expectVectorNear(box.min, Vector3<Float32>{ -1.0f });
    expectVectorNear(box.max, Vector3<Float32>{ 1.0f });

    box.merge(Aabb::fromCenterExtent(Vector3<Float32>{ 3.0f, 0.0f, 0.0f }, Vector3<Float32>{ 1.0f }));

    expectVectorNear(box.min, Vector3<Float32>{ -1.0f });
    expectVectorNear(box.max, Vector3<Float32>{ 4.0f, 1.0f, 1.0f });
}

TEST(AabbTest, ContainsIsInclusiveOnBoundary)
{
    const Aabb box = Aabb::fromCenterExtent(Vector3<Float32>{ 0.0f }, Vector3<Float32>{ 1.0f });

    EXPECT_TRUE(box.contains(Vector3<Float32>{ 0.0f }));
    EXPECT_TRUE(box.contains(Vector3<Float32>{ 1.0f, -1.0f, 1.0f }));
    EXPECT_FALSE(box.contains(Vector3<Float32>{ 1.001f, 0.0f, 0.0f }));
}

TEST(AabbTest, TransformByIdentityIsUnchanged)
{
    const Aabb box{
        Vector3<Float32>{ -1.0f, 0.0f, 2.0f },
        Vector3<Float32>{  3.0f, 1.0f, 4.0f }
    };
    const Aabb result = box.transform(simd::matrixIdentity());

    expectVectorNear(result.min, box.min);
    expectVectorNear(result.max, box.max);
}

TEST(AabbTest, TransformAppliesScaleRotationAndTranslation)
{
    // Box of half-size (2, 1, 1) at the origin, rotated 90 degrees about Y, then scaled x3 and translated.
    const Aabb box = Aabb::fromCenterExtent(Vector3<Float32>{ 0.0f }, Vector3<Float32>{ 2.0f, 1.0f, 1.0f });
    const simd::Matrix3x4F transform = simd::matrixFromQuatTranslationScale(
        simd::quatFromAxisAngle(simd::vectorSet(0.0f, 1.0f, 0.0f, 0.0f), Constants<Float32>::halfPi),
        simd::vectorSet(10.0f, 0.0f, -5.0f, 0.0f),
        3.0f
    );

    const Aabb result = box.transform(transform);

    // The long X axis maps onto Z after the rotation.
    expectVectorNear(result.getCenter(), Vector3<Float32>{ 10.0f, 0.0f, -5.0f });
    expectVectorNear(result.getExtent(), Vector3<Float32>{ 3.0f, 3.0f, 6.0f });
}

TEST(AabbTest, TransformEnclosesEveryTransformedCorner)
{
    const Aabb box{
        Vector3<Float32>{ -1.0f, -2.0f, 0.5f },
        Vector3<Float32>{  2.0f,  1.0f, 3.0f }
    };
    const simd::Matrix3x4F transform = simd::matrixFromQuatTranslation(
        simd::quatFromAxisAngle(simd::vectorNormalize3(simd::vectorSet(1.0f, 2.0f, 3.0f, 0.0f)), 0.7f),
        simd::vectorSet(4.0f, -1.0f, 2.0f, 0.0f)
    );

    const Aabb result = box.transform(transform);
    const Aabb inflated = Aabb::fromCenterExtent(result.getCenter(), result.getExtent() + kEps);

    for (UInt32 corner = 0; corner < 8; ++corner)
    {
        const simd::Vector4F point = simd::vectorSet(
            (corner & 1u) != 0u ? box.max.x : box.min.x,
            (corner & 2u) != 0u ? box.max.y : box.min.y,
            (corner & 4u) != 0u ? box.max.z : box.min.z,
            0.0f
        );
        const simd::Vector4F moved = simd::matrixMulPoint3(point, transform);

        EXPECT_TRUE(inflated.contains(
            Vector3<Float32>{ simd::vectorGetX(moved), simd::vectorGetY(moved), simd::vectorGetZ(moved) }
        )) << "corner "
           << corner;
    }
}

TEST(AabbTest, TransformKeepsEmptyBoxEmpty)
{
    const Aabb result = Aabb{}.transform(simd::matrixIdentity());

    EXPECT_TRUE(result.isEmpty());
}

TEST(AabbTest, ScalarMatrix3x4TransformMatchesSimdPath)
{
    const Aabb box{
        Vector3<Float32>{ -1.0f, -2.0f, 0.5f },
        Vector3<Float32>{  2.0f,  1.0f, 3.0f }
    };
    const simd::Matrix3x4F simdTransform = simd::matrixFromQuatTranslationScale(
        simd::quatFromAxisAngle(simd::vectorNormalize3(simd::vectorSet(1.0f, 2.0f, 3.0f, 0.0f)), 0.7f),
        simd::vectorSet(4.0f, -1.0f, 2.0f, 0.0f),
        simd::vectorSet(2.0f, 1.0f, 0.5f, 0.0f)
    );
    const Aabb expected = box.transform(simdTransform);

    const Aabb result = box.transform(Matrix3x4F::fromSimd(simdTransform));

    expectVectorNear(result.min, expected.min);
    expectVectorNear(result.max, expected.max);
    EXPECT_TRUE(Aabb{}.transform(Matrix3x4F::identity()).isEmpty());
}

TEST(AabbTest, ScalarMatrix4x4TransformMatchesSimdPathAndIgnoresProjectiveRow)
{
    const Aabb box = Aabb::fromCenterExtent(Vector3<Float32>{ 1.0f, 2.0f, 3.0f }, Vector3<Float32>{ 2.0f, 1.0f, 1.0f });
    const simd::Matrix3x4F simdTransform = simd::matrixFromQuatTranslation(
        simd::quatFromAxisAngle(simd::vectorSet(0.0f, 1.0f, 0.0f, 0.0f), Constants<Float32>::halfPi),
        simd::vectorSet(10.0f, 0.0f, -5.0f, 0.0f)
    );
    const Aabb expected = box.transform(simdTransform);
    Matrix4x4F affine{ Matrix3x4F::fromSimd(simdTransform) };
    affine.m30 = 7.0f;   // A projective row would change a perspective transform; the affine overload drops it.

    const Aabb result = box.transform(affine);

    expectVectorNear(result.min, expected.min);
    expectVectorNear(result.max, expected.max);
    EXPECT_TRUE(Aabb{}.transform(Matrix4x4F::identity()).isEmpty());
}

}   // namespace gp::math::tests
