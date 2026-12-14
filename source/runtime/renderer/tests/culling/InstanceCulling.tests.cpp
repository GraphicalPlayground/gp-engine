// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/InstanceCulling.hpp"
#include "maths/vector/Vector3.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr UInt32 kDrawCount = 37u;
constexpr UInt32 kViewStride = 64u;

/// @brief Reverse-Z camera at `(1, 2, 6)` looking at the origin: asymmetric, so a transposed packing shows up.
[[nodiscard]] math::Matrix4x4F makeViewProjection() noexcept
{
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtRH(
        math::Vector3F{ 1.0f, 2.0f, 6.0f }, math::Vector3F{ 0.0f, 0.0f, 0.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    return math::Matrix4x4F::perspectiveReverseZRH(1.0f, 1.5f, 0.1f, 50.0f) * view;
}

/// @brief A view whose Hi-Z matrix differs from its culling matrix.
[[nodiscard]] CullingViewParams makeView() noexcept
{
    CullingViewParams view{};
    view.viewProj = makeViewProjection();
    view.hzbViewProj = math::Matrix4x4F::lookAtRH(
        math::Vector3F{ -3.0f, 1.0f, 2.0f }, math::Vector3F{ 0.0f, 0.0f, 0.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    view.hzbWidth = 960u;
    view.hzbHeight = 540u;
    view.hzbMipCount = 10u;
    return view;
}

}   // namespace

TEST(InstanceCullingTest, HzbMatrixIsPackedColumnMajor)
{
    const CullingViewParams view = makeView();
    const InstanceCullGlobals globals =
        makeInstanceCullGlobals(view, kDrawCount, true, true, kViewStride, CullPass::Pass1);
    for (UInt32 row = 0u; row < 4u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            EXPECT_FLOAT_EQ(globals.hzbViewProj[column * 4u + row], view.hzbViewProj(row, column));
        }
    }
}

TEST(InstanceCullingTest, Pass1PacksTheFrustumOfTheCullingMatrix)
{
    const CullingViewParams view = makeView();
    const InstanceCullGlobals globals =
        makeInstanceCullGlobals(view, kDrawCount, true, false, kViewStride, CullPass::Pass1);
    Float32 expected[6][4]{};
    packFrustumPlanes(view.viewProj, expected);
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        for (UInt32 c = 0u; c < 4u; ++c)
        {
            EXPECT_FLOAT_EQ(globals.frustumPlanes[p][c], expected[p][c]);
        }
    }
}

TEST(InstanceCullingTest, Pass2LeavesTheFrustumPlanesZero)
{
    const InstanceCullGlobals globals =
        makeInstanceCullGlobals(makeView(), kDrawCount, true, true, kViewStride, CullPass::Pass2);
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        for (UInt32 c = 0u; c < 4u; ++c)
        {
            EXPECT_FLOAT_EQ(globals.frustumPlanes[p][c], 0.0f);
        }
    }
}

TEST(InstanceCullingTest, CullParamsCarryCountTogglesAndMaxMip)
{
    const InstanceCullGlobals enabled =
        makeInstanceCullGlobals(makeView(), kDrawCount, true, true, kViewStride, CullPass::Pass1);
    EXPECT_FLOAT_EQ(enabled.cullParams[0], 37.0f);
    EXPECT_FLOAT_EQ(enabled.cullParams[1], 1.0f);
    EXPECT_FLOAT_EQ(enabled.cullParams[2], 1.0f);
    EXPECT_FLOAT_EQ(enabled.cullParams[3], 9.0f);

    const InstanceCullGlobals disabled =
        makeInstanceCullGlobals(makeView(), kDrawCount, false, false, kViewStride, CullPass::Pass1);
    EXPECT_FLOAT_EQ(disabled.cullParams[1], 0.0f);
    EXPECT_FLOAT_EQ(disabled.cullParams[2], 0.0f);
}

TEST(InstanceCullingTest, HzbSizeCarriesExtentStrideAndPass)
{
    const InstanceCullGlobals pass1 =
        makeInstanceCullGlobals(makeView(), kDrawCount, true, true, kViewStride, CullPass::Pass1);
    EXPECT_FLOAT_EQ(pass1.hzbSize[0], 960.0f);
    EXPECT_FLOAT_EQ(pass1.hzbSize[1], 540.0f);
    EXPECT_FLOAT_EQ(pass1.hzbSize[2], 64.0f);
    EXPECT_FLOAT_EQ(pass1.hzbSize[3], 0.0f);

    const InstanceCullGlobals pass2 =
        makeInstanceCullGlobals(makeView(), kDrawCount, true, true, kViewStride, CullPass::Pass2);
    EXPECT_FLOAT_EQ(pass2.hzbSize[3], 1.0f);
}

TEST(InstanceCullingTest, CascadeMatricesAreLeftForTheCaller)
{
    const InstanceCullGlobals globals =
        makeInstanceCullGlobals(makeView(), kDrawCount, true, true, kViewStride, CullPass::Pass1);
    for (UInt32 c = 0u; c < kDirectionalShadowCascadeCount; ++c)
    {
        for (UInt32 i = 0u; i < 16u; ++i)
        {
            EXPECT_FLOAT_EQ(globals.cascadeViewProj[c][i], 0.0f);
        }
    }
}

}   // namespace gp::renderer::tests
