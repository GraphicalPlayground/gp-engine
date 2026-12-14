// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shadows/ShadowCascades.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr Float32 kNear = 0.1f;
constexpr Float32 kFar = 200.0f;
constexpr UInt32 kMapSize = 2048u;
constexpr Float32 kMaxDistance = 80.0f;

/// @brief The fixed camera every test shades: right-handed Reverse-Z, looking from `(3, 2, -6)` toward `(0.5, 0, 1)`.
/// @return Its unjittered view-projection.
[[nodiscard]] math::Matrix4x4F makeCameraViewProjection() noexcept
{
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtRH(
        math::Vector3F{ 3.0f, 2.0f, -6.0f }, math::Vector3F{ 0.5f, 0.0f, 1.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    return math::Matrix4x4F::perspectiveReverseZRH(1.1f, 16.0f / 9.0f, kNear, kFar) * view;
}

/// @brief Cascade view-projections the hand-rolled column-major math produced for this camera before P2.2, stored as
///        it uploaded them: element `(row, column)` at `[column * 4 + row]`.
constexpr Float32 kGoldenCascades[kDirectionalShadowCascadeCount][16] = {
    {  -0.0682581365f,
     -0.0330965482f,
     0.00403926382f, 0.0f,
     0.0f,  0.0468867719f,
     0.0107713696f, 0.0f,
     -0.0409548879f,
     0.0551609062f, -0.00673210574f,
     0.0f, 0.0302733611f,
     0.107421875f,0.474841595f,
     1.0f              },
    {    -0.03421418f,
     -0.0165895429f,
     0.00302970014f, 0.0f,
     0.0f,  0.0235018488f,
     0.00807920005f, 0.0f,
     -0.0205285102f,
     0.0276492331f, -0.00504949968f,
     0.0f, 0.0888671875f,
     -0.183593675f,
     0.555878937f, 1.0f },
    {  -0.0191084761f,
     -0.00926518999f,
     0.00217003794f, 0.0f,
     0.0f,  0.0131256841f,
     0.0057867677f, 0.0f,
     -0.0114650866f,
     0.0154419802f, -0.00361672952f,
     0.0f,  0.104492188f,
     -0.279296905f,
     0.611375213f, 1.0f },
    { -0.00836068578f,
     -0.00405387301f,
     0.00118829834f, 0.0f,
     0.0f, 0.00574298622f,
     0.00316879549f, 0.0f,
     -0.00501641212f,
     0.00675645471f, -0.00198049704f,
     0.0f,  0.101562463f,
     -0.302734375f,
     0.65193373f, 1.0f },
};

/// @brief Cascade far distances the pre-P2.2 code produced for this camera.
constexpr Float32 kGoldenSplits[kDirectionalShadowCascadeCount] = { 9.32625675f, 19.5781345f, 35.2845764f, 80.0f };

}   // namespace

TEST(ShadowCascadesTest, MatchesThePreRefactorGolden)
{
    math::Matrix4x4F cascades[kDirectionalShadowCascadeCount]{};
    Float32 splits[kDirectionalShadowCascadeCount]{};
    computeShadowCascades(
        makeCameraViewProjection().inversed(),
        kNear,
        kFar,
        math::Vector3F{ 0.3f, 0.8f, -0.5f },
        kMapSize,
        kMaxDistance,
        cascades,
        splits
    );

    for (UInt32 c = 0u; c < kDirectionalShadowCascadeCount; ++c)
    {
        EXPECT_NEAR(splits[c], kGoldenSplits[c], 1.0e-4f) << "cascade " << c;
        for (UInt32 row = 0u; row < 4u; ++row)
        {
            for (UInt32 column = 0u; column < 4u; ++column)
            {
                EXPECT_NEAR(cascades[c](row, column), kGoldenCascades[c][column * 4u + row], 1.0e-5f)
                    << "cascade " << c << " (" << row << ", " << column << ")";
            }
        }
    }
}

TEST(ShadowCascadesTest, EachCascadeEnclosesItsSliceOfTheCameraFrustum)
{
    const math::Matrix4x4F inverseViewProjection = makeCameraViewProjection().inversed();
    math::Matrix4x4F cascades[kDirectionalShadowCascadeCount]{};
    Float32 splits[kDirectionalShadowCascadeCount]{};
    computeShadowCascades(
        inverseViewProjection,
        kNear,
        kFar,
        math::Vector3F{ 0.3f, 0.8f, -0.5f },
        kMapSize,
        kMaxDistance,
        cascades,
        splits
    );

    // Slice c spans view depths [splits[c - 1], splits[c]]; sample its 8 corners along the frustum edges.
    Float32 previousSplit = kNear;
    for (UInt32 c = 0u; c < kDirectionalShadowCascadeCount; ++c)
    {
        EXPECT_GT(splits[c], previousSplit) << "cascade " << c;
        const Float32 t[2] = { (previousSplit - kNear) / (kFar - kNear), (splits[c] - kNear) / (kFar - kNear) };
        for (const Float32 ndcX: { -1.0f, 1.0f })
        {
            for (const Float32 ndcY: { -1.0f, 1.0f })
            {
                const math::Vector3F nearCorner =
                    inverseViewProjection.projectPoint(math::Vector3F{ ndcX, ndcY, 1.0f });
                const math::Vector3F farCorner = inverseViewProjection.projectPoint(math::Vector3F{ ndcX, ndcY, 0.0f });
                for (const Float32 along: t)
                {
                    const math::Vector3F corner = nearCorner + (farCorner - nearCorner) * along;
                    const math::Vector3F shadowNdc = cascades[c].projectPoint(corner);
                    EXPECT_LE(gp::math::abs(shadowNdc.x), 1.0f) << "cascade " << c;
                    EXPECT_LE(gp::math::abs(shadowNdc.y), 1.0f) << "cascade " << c;
                    EXPECT_GT(shadowNdc.z, 0.0f) << "cascade " << c;
                    EXPECT_LT(shadowNdc.z, 1.0f) << "cascade " << c;
                }
            }
        }
        previousSplit = splits[c];
    }
    EXPECT_FLOAT_EQ(splits[kDirectionalShadowCascadeCount - 1u], kMaxDistance);
}

TEST(ShadowCascadesTest, ZeroSunAndDegenerateInputsStillYieldFiniteCascades)
{
    math::Matrix4x4F cascades[kDirectionalShadowCascadeCount]{};
    Float32 splits[kDirectionalShadowCascadeCount]{};
    computeShadowCascades(
        makeCameraViewProjection().inversed(), 0.0f, 0.0f, math::Vector3F{ 0.0f }, 0u, 1000.0f, cascades, splits
    );

    // Near falls back to 0.1 and far to 100, so the last split covers the camera's whole fallback range.
    EXPECT_FLOAT_EQ(splits[kDirectionalShadowCascadeCount - 1u], 100.0f);
    for (UInt32 c = 0u; c < kDirectionalShadowCascadeCount; ++c)
    {
        EXPECT_TRUE(cascades[c].isFinite()) << "cascade " << c;
    }
}

}   // namespace gp::renderer::tests
