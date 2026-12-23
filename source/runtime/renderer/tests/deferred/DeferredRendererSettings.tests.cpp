// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/DeferredRenderer.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Every cluster test the settings can enable.
constexpr ClusterCullFlags kSettingsTests =
    ClusterCullFlags::Frustum | ClusterCullFlags::NormalCone | ClusterCullFlags::Subpixel | ClusterCullFlags::HZB;

}   // namespace

/// @brief Hosts start on the full renderer without setting anything.
TEST(DeferredRendererSettingsTest, DefaultsSelectTheFullRenderer)
{
    const DeferredRendererSettings settings{};
    EXPECT_TRUE(settings.useVisibilityBuffer);
    EXPECT_TRUE(settings.useClusterMeshShaders);
    EXPECT_TRUE(settings.useClusterDag);
    EXPECT_TRUE(settings.enableVirtualShadowMaps);
    EXPECT_TRUE(settings.enableTAA);
    EXPECT_TRUE(settings.enableDenoiser);
    EXPECT_FALSE(settings.enablePathTracing);
}

TEST(DeferredRendererSettingsTest, HzbCullingNeedsGpuCullingOcclusionAndALiveCamera)
{
    DeferredRendererSettings settings{};
    EXPECT_TRUE(settings.canCullWithHzb());

    settings.freezeCulling = true;
    EXPECT_FALSE(settings.canCullWithHzb());

    settings = DeferredRendererSettings{};
    settings.enableHZBOcclusion = false;
    EXPECT_FALSE(settings.canCullWithHzb());

    settings = DeferredRendererSettings{};
    settings.enableGPUCulling = false;
    EXPECT_FALSE(settings.canCullWithHzb());
}

TEST(DeferredRendererSettingsTest, DefaultsEnableEveryClusterTestWhenHzbIsUsable)
{
    const DeferredRendererSettings settings{};
    EXPECT_EQ(settings.getClusterCullFlags(true), kSettingsTests);
    EXPECT_EQ(settings.getClusterCullFlags(false), kSettingsTests & ~ClusterCullFlags::HZB);
}

TEST(DeferredRendererSettingsTest, NoClusterTestWithoutGpuCulling)
{
    DeferredRendererSettings settings{};
    settings.enableGPUCulling = false;
    EXPECT_EQ(settings.getClusterCullFlags(true), ClusterCullFlags::None);
}

TEST(DeferredRendererSettingsTest, EachClusterTestFollowsItsToggle)
{
    DeferredRendererSettings settings{};
    settings.enableClusterFrustumCull = false;
    EXPECT_EQ(settings.getClusterCullFlags(true), kSettingsTests & ~ClusterCullFlags::Frustum);

    settings = DeferredRendererSettings{};
    settings.enableClusterConeCull = false;
    EXPECT_EQ(settings.getClusterCullFlags(true), kSettingsTests & ~ClusterCullFlags::NormalCone);

    settings = DeferredRendererSettings{};
    settings.enableClusterSubpixelCull = false;
    EXPECT_EQ(settings.getClusterCullFlags(true), kSettingsTests & ~ClusterCullFlags::Subpixel);
}

TEST(DeferredRendererSettingsTest, FrozenCullingDropsOnlyTheHzbTest)
{
    DeferredRendererSettings settings{};
    settings.freezeCulling = true;
    EXPECT_EQ(settings.getClusterCullFlags(true), kSettingsTests & ~ClusterCullFlags::HZB);
}

TEST(DeferredRendererSettingsTest, RasterRoutingBitsAreNeverSet)
{
    const DeferredRendererSettings settings{};
    const ClusterCullFlags routing = ClusterCullFlags::SplitSwRaster | ClusterCullFlags::PageStreaming;
    EXPECT_EQ(settings.getClusterCullFlags(true) & routing, ClusterCullFlags::None);
}

}   // namespace gp::renderer::tests
