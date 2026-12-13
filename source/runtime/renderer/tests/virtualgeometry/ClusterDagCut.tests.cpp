// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/ClusterDagGpuRunner.hpp"
#include "../support/CubeSphereClusterDag.hpp"
#include "../support/RendererTestRHI.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

}   // namespace

/// @brief Live Vulkan GPU test of `RND-1004`: runs level-batched indirect BFS (`seedCS` + `traverseNodeCS`)
///        over a 4-level closed-manifold Cube-Sphere Cluster DAG (3,072 leaf tris -> 12 root tris), verifying:
///        1. Zero boundary cracks across uniform distances and mixed-LOD close-up cuts.
///        2. Bounded triangle count as the camera zooms in (frustum + `<= 1px` LOD cut).
///        3. Two-Pass Reverse-Z Hi-Z node occlusion in Pass 1 and 100% disocclusion recovery in Pass 2.
TEST(ClusterDagCutTest, GpuBfsSelectsCrackFreeLodCutBoundsTrianglesAndRecoversHzbDisocclusionOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ASSERT_EQ(dag.clusters.size(), 96u + 24u + 6u + 1u);
    ClusterDagGpuRunner runner(dag);
    ASSERT_TRUE(runner.isValid());

    const rhi::resource::TextureRef hzbClearTex = createSolidHzbTexture("DagHzbClear", 0.0f);
    const rhi::resource::TextureRef hzbOccludedTex = createSolidHzbTexture("DagHzbOccluded", 0.95f);
    ASSERT_TRUE(hzbClearTex.isValid() && hzbOccludedTex.isValid());

    const auto runGpuBfs = [&runner](
                               const Vec3& eye,
                               const gp::UInt32 cullFlagMask,
                               const gp::Float32 pixelThreshold,
                               rhi::resource::Texture* const hzbTex,
                               const bool isPass2FromOccluded,
                               gp::Vector<rendercore::VisibleCluster>& outVisible,
                               ClusterDagTraverseStats& outStats,
                               gp::UInt32& outOccludedNodes,
                               gp::UInt32& outHwCount,
                               gp::UInt32& outSwCount
                           ) -> void
    {
        ClusterDagGpuRunDesc desc{};
        desc.eye = eye;
        desc.cullFlags = cullFlagMask;
        desc.pixelThreshold = pixelThreshold;
        desc.hzb = hzbTex;
        desc.isPass2FromOccluded = isPass2FromOccluded;
        ClusterDagGpuRunResult result{};
        runner.run(desc, result);
        outVisible = std::move(result.visible);
        outStats = result.stats;
        outOccludedNodes = result.occludedNodes;
        outHwCount = result.hwCount;
        outSwCount = result.swCount;
    };

    gp::Vector<rendercore::VisibleCluster> vis{};
    ClusterDagTraverseStats stats{};
    gp::UInt32 occCount = 0u;
    gp::UInt32 hwCount = 0u;
    gp::UInt32 swCount = 0u;

    // 1. Far camera (z = 400): selects single root cluster (12 triangles, tiny projected size -> SW classified!) with 0
    // cracks.
    runGpuBfs(Vec3{ 0.0f, 0.0f, 400.0f }, 0u, 1.0f, hzbClearTex.get(), false, vis, stats, occCount, hwCount, swCount);
    EXPECT_EQ(vis.size(), 1u);
    EXPECT_EQ(stats.visibleTriangles, 12u);
    EXPECT_EQ(countBoundaryCracks(dag, vis), 0u);
    EXPECT_EQ(swCount, 1u);
    EXPECT_NE(vis[0u].flags & rendercore::kVisibleClusterFlagSwRaster, 0u);

    // 1b. Same far camera with `SplitSwRaster` enabled: SW cluster routes exclusively to SW indirect args (`hwCount ==
    // 0`, `swCount == 1`).
    runGpuBfs(
        Vec3{ 0.0f, 0.0f, 400.0f },
        static_cast<gp::UInt32>(ClusterCullFlags::SplitSwRaster),
        1.0f,
        hzbClearTex.get(),
        false,
        vis,
        stats,
        occCount,
        hwCount,
        swCount
    );
    EXPECT_EQ(hwCount, 0u);
    EXPECT_EQ(swCount, 1u);
    EXPECT_EQ(stats.clustersSelected, 1u);

    // 2. Mixed-LOD close-up off-axis camera (no frustum cull so full closed sphere is emitted):
    //    verifies GPU selects a genuine mixed-LOD cut (leaves on near pole + coarser clusters on far pole) with
    //    ZERO boundary cracks!
    runGpuBfs(Vec3{ 0.0f, 1.35f, 0.25f }, 0u, 14.0f, hzbClearTex.get(), false, vis, stats, occCount, hwCount, swCount);
    ASSERT_GT(vis.size(), 6u);
    EXPECT_LT(vis.size(), 96u);
    EXPECT_EQ(countBoundaryCracks(dag, vis), 0u);
    EXPECT_GT(hwCount, 0u);
    bool hasLeaf = false;
    bool hasCoarse = false;
    for (const rendercore::VisibleCluster& vc: vis)
    {
        if (dag.clusterSourceGroups[vc.meshletIndex] == kClusterDagLeafSourceGroup)
        {
            hasLeaf = true;
        }
        else
        {
            hasCoarse = true;
        }
    }
    EXPECT_TRUE(hasLeaf && hasCoarse);

    // 3. Zoom sweep with Frustum culling + 1px LOD cut + SplitSwRaster: triangle count stays strictly bounded below
    //    full leaf count (3,072) and HW + SW counts partition all selected clusters cleanly.
    const gp::Float32 zoomDistances[4]{ 400.0f, 60.0f, 25.0f, 1.15f };
    for (const gp::Float32 dist: zoomDistances)
    {
        runGpuBfs(
            Vec3{ 0.0f, 0.0f, dist },
            static_cast<gp::UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::SplitSwRaster),
            1.0f,
            hzbClearTex.get(),
            false,
            vis,
            stats,
            occCount,
            hwCount,
            swCount
        );
        EXPECT_GT(stats.visibleTriangles, 0u) << "dist=" << dist;
        EXPECT_LT(stats.visibleTriangles, 3072u) << "dist=" << dist;
        EXPECT_EQ(hwCount + swCount, stats.clustersSelected) << "dist=" << dist;
    }

    // 4. Two-Pass Reverse-Z Hi-Z occlusion + disocclusion recovery:
    //    Pass 1 sees full occluder (`0.95`) -> culls root BVH node into `gPass1OccludedNodes`, 0 visible clusters.
    const gp::UInt32 hzbMask = static_cast<gp::UInt32>(ClusterCullFlags::HZB);
    runGpuBfs(
        Vec3{ 0.0f, 0.0f, 20.0f }, hzbMask, 1.0f, hzbOccludedTex.get(), false, vis, stats, occCount, hwCount, swCount
    );
    EXPECT_EQ(vis.size(), 0u);
    EXPECT_GT(stats.nodesHzbCulled, 0u);
    EXPECT_GT(occCount, 0u);

    //    Pass 2 re-traverses `gPass1OccludedNodes` against clear `HZBPass1` (`0.0`) -> 100% crack-free recovery!
    runGpuBfs(
        Vec3{ 0.0f, 0.0f, 20.0f }, hzbMask, 1.0f, hzbClearTex.get(), true, vis, stats, occCount, hwCount, swCount
    );
    EXPECT_GT(vis.size(), 0u);
    EXPECT_EQ(countBoundaryCracks(dag, vis), 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Verifies CPU HW vs. SW cluster classification thresholds match `RND-1101` (`<= 4 px` triangles -> SW,
///        large triangles / alpha-masked / oversized bounds -> HW).
TEST(ClusterDagCutTest, ClassifyClusterSwRasterRoutesSmallAndLargeTriangles)
{
    // Sub-pixel / 1-4 px micropolygon clusters -> SW.
    EXPECT_TRUE(classifyClusterSwRaster(8.0f, 8.0f, 64u, false));      // avg edge ~1.4 px
    EXPECT_TRUE(classifyClusterSwRaster(20.0f, 20.0f, 100u, false));   // avg edge ~2.8 px
    EXPECT_TRUE(classifyClusterSwRaster(0.5f, 0.5f, 32u, false));      // sub-pixel

    // Large-triangle clusters -> HW.
    EXPECT_FALSE(classifyClusterSwRaster(120.0f, 120.0f, 64u, false));   // > 32 px bounds & large tris
    EXPECT_FALSE(classifyClusterSwRaster(40.0f, 40.0f, 16u, false));     // avg edge ~14 px > 4 px

    // A thin cluster with a small average edge may still hold one triangle wider than 32 px -> HW (P3.2).
    EXPECT_TRUE(classifyClusterSwRaster(32.0f, 10.0f, 124u, false));    // bounds at the cap: every triangle <= 32 px
    EXPECT_FALSE(classifyClusterSwRaster(40.0f, 10.0f, 124u, false));   // avg edge ~2.5 px, but bounds > 32 px

    // Alpha-masked clusters always route to HW regardless of small screen size.
    EXPECT_FALSE(classifyClusterSwRaster(8.0f, 8.0f, 64u, true));
}

}   // namespace gp::renderer::tests
