// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/CullingViewParams.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/vector/Vector3.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr Float32 kNear = 0.1f;
constexpr Float32 kFar = 100.0f;

/// @brief Right-handed Reverse-Z camera at `(0, 0, 5)` looking at the origin.
/// @return Its view-projection.
[[nodiscard]] math::Matrix4x4F makeViewProjection() noexcept
{
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtRH(
        math::Vector3F{ 0.0f, 0.0f, 5.0f }, math::Vector3F{ 0.0f, 0.0f, 0.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    return math::Matrix4x4F::perspectiveReverseZRH(1.0f, 16.0f / 9.0f, kNear, kFar) * view;
}

/// @brief Signed distance of `point` to packed plane `plane` (`n.p + d`).
[[nodiscard]] Float32 signedDistance(const Float32 (&plane)[4], const math::Vector3F& point) noexcept
{
    return plane[0] * point.x + plane[1] * point.y + plane[2] * point.z + plane[3];
}

}   // namespace

TEST(CullingViewParamsTest, HzbMaxMipIsLastMipIndex)
{
    CullingViewParams view{};
    view.hzbMipCount = 11u;
    EXPECT_EQ(view.getHzbMaxMip(), 10u);
    view.hzbMipCount = 1u;
    EXPECT_EQ(view.getHzbMaxMip(), 0u);
}

TEST(CullingViewParamsTest, HzbMaxMipClampsAnEmptyPyramidToZero)
{
    CullingViewParams view{};
    view.hzbMipCount = 0u;
    EXPECT_EQ(view.getHzbMaxMip(), 0u);
}

TEST(CullingViewParamsTest, CullPassMatchesTheShaderPassWord)
{
    EXPECT_EQ(static_cast<UInt32>(CullPass::Pass1), 0u);
    EXPECT_EQ(static_cast<UInt32>(CullPass::Pass2), 1u);
}

TEST(CullingViewParamsTest, PackedFrustumPlanesAreUnitLength)
{
    Float32 planes[6][4]{};
    packFrustumPlanes(makeViewProjection(), planes);
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        const Float32 length =
            math::sqrt(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
        EXPECT_NEAR(length, 1.0f, 1e-4f) << "plane " << p;
    }
}

TEST(CullingViewParamsTest, PackedFrustumPlanesFaceInward)
{
    Float32 planes[6][4]{};
    packFrustumPlanes(makeViewProjection(), planes);
    const math::Vector3F inside{ 0.0f, 0.0f, 0.0f };   // 5 units in front of the camera.
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        EXPECT_GT(signedDistance(planes[p], inside), 0.0f) << "plane " << p;
    }
}

TEST(CullingViewParamsTest, PackedFrustumPlanesRejectPointsBehindAndBeyond)
{
    Float32 planes[6][4]{};
    packFrustumPlanes(makeViewProjection(), planes);
    const math::Vector3F behind{ 0.0f, 0.0f, 6.0f };
    const math::Vector3F beyondFar{ 0.0f, 0.0f, 5.0f - kFar - 1.0f };
    const math::Vector3F farLeft{ -100.0f, 0.0f, 0.0f };
    const math::Vector3F* const outside[] = { &behind, &beyondFar, &farLeft };
    for (const math::Vector3F* const point: outside)
    {
        bool isRejected = false;
        for (UInt32 p = 0u; p < 6u; ++p)
        {
            isRejected = isRejected || signedDistance(planes[p], *point) < 0.0f;
        }
        EXPECT_TRUE(isRejected) << "point (" << point->x << ", " << point->y << ", " << point->z << ")";
    }
}

}   // namespace gp::renderer::tests
