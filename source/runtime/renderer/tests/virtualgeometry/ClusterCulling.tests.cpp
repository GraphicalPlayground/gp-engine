// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterCulling.hpp"
#include "maths/vector/Vector3.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr UInt32 kMaxVisibleClusters = 4096u;

/// @brief A Pass 1 view: distinct culling and Hi-Z matrices, a non-square viewport and a 10-mip Hi-Z.
[[nodiscard]] CullingViewParams makeView() noexcept
{
    CullingViewParams view{};
    const math::Matrix4x4F lookAt = math::Matrix4x4F::lookAtRH(
        math::Vector3F{ 1.0f, 2.0f, 6.0f }, math::Vector3F{ 0.0f, 0.0f, 0.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    view.viewProj = math::Matrix4x4F::perspectiveReverseZRH(1.0f, 1.5f, 0.1f, 50.0f) * lookAt;
    view.hzbViewProj = lookAt;
    view.cameraPosition[0] = 1.0f;
    view.cameraPosition[1] = 2.0f;
    view.cameraPosition[2] = 6.0f;
    view.viewportWidth = 1920u;
    view.viewportHeight = 1080u;
    view.hzbWidth = 960u;
    view.hzbHeight = 540u;
    view.hzbMipCount = 10u;
    return view;
}

}   // namespace

TEST(ClusterCullingTest, MatricesArePackedColumnMajor)
{
    const CullingViewParams view = makeView();
    const ClusterCullParams globals =
        makeClusterCullGlobals(view, ClusterCullFlags::All, kMaxVisibleClusters, CullPass::Pass1);
    for (UInt32 row = 0u; row < 4u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            EXPECT_FLOAT_EQ(globals.viewProj[column * 4u + row], view.viewProj(row, column));
            EXPECT_FLOAT_EQ(globals.hzbViewProj[column * 4u + row], view.hzbViewProj(row, column));
        }
    }
}

TEST(ClusterCullingTest, FrustumIsPackedFromTheCullingMatrixInBothPasses)
{
    const CullingViewParams view = makeView();
    Float32 expected[6][4]{};
    packFrustumPlanes(view.viewProj, expected);
    const CullPass passes[] = { CullPass::Pass1, CullPass::Pass2 };
    for (const CullPass pass: passes)
    {
        const ClusterCullParams globals =
            makeClusterCullGlobals(view, ClusterCullFlags::All, kMaxVisibleClusters, pass);
        for (UInt32 p = 0u; p < 6u; ++p)
        {
            for (UInt32 c = 0u; c < 4u; ++c)
            {
                EXPECT_FLOAT_EQ(globals.frustumPlanes[p][c], expected[p][c]);
            }
        }
    }
}

TEST(ClusterCullingTest, CameraAndViewportAreCopied)
{
    const ClusterCullParams globals =
        makeClusterCullGlobals(makeView(), ClusterCullFlags::All, kMaxVisibleClusters, CullPass::Pass1);
    EXPECT_FLOAT_EQ(globals.cameraPosition[0], 1.0f);
    EXPECT_FLOAT_EQ(globals.cameraPosition[1], 2.0f);
    EXPECT_FLOAT_EQ(globals.cameraPosition[2], 6.0f);
    EXPECT_FLOAT_EQ(globals.cameraPosition[3], 0.0f);
    EXPECT_FLOAT_EQ(globals.viewportSize[0], 1920.0f);
    EXPECT_FLOAT_EQ(globals.viewportSize[1], 1080.0f);
    EXPECT_FLOAT_EQ(globals.viewportSize[2], 960.0f);
    EXPECT_FLOAT_EQ(globals.viewportSize[3], 540.0f);
}

TEST(ClusterCullingTest, CullFlagsCarryFlagsMaxMipCapacityAndPass)
{
    const ClusterCullFlags flags = ClusterCullFlags::Frustum | ClusterCullFlags::SplitSwRaster;
    const ClusterCullParams pass1 = makeClusterCullGlobals(makeView(), flags, kMaxVisibleClusters, CullPass::Pass1);
    EXPECT_EQ(pass1.cullFlags[0], static_cast<UInt32>(flags));
    EXPECT_EQ(pass1.cullFlags[1], 9u);
    EXPECT_EQ(pass1.cullFlags[2], kMaxVisibleClusters);
    EXPECT_EQ(pass1.cullFlags[3], 0u);

    const ClusterCullParams pass2 = makeClusterCullGlobals(makeView(), flags, kMaxVisibleClusters, CullPass::Pass2);
    EXPECT_EQ(pass2.cullFlags[3], 1u);
}

}   // namespace gp::renderer::tests
