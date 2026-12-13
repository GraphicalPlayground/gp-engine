// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagViews.hpp"
#include "../support/ClusterDagGpuRunner.hpp"
#include "../support/CubeSphereClusterDag.hpp"
#include "../support/RendererTestRHI.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief A DAG view: 1080p, 60 degrees vertical FOV, 10-mip Hi-Z.
[[nodiscard]] CullingViewParams makeDagView() noexcept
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
    view.tanHalfFov = 0.57735f;
    view.viewportWidth = 1920u;
    view.viewportHeight = 1080u;
    view.hzbWidth = 960u;
    view.hzbHeight = 540u;
    view.hzbMipCount = 10u;
    return view;
}

/// @brief Orders clusters by instance, meshlet, then flags, so two emission orders compare equal.
[[nodiscard]] bool isClusterBefore(const rendercore::VisibleCluster& a, const rendercore::VisibleCluster& b) noexcept
{
    if (a.instanceIndex != b.instanceIndex)
    {
        return a.instanceIndex < b.instanceIndex;
    }
    if (a.meshletIndex != b.meshletIndex)
    {
        return a.meshletIndex < b.meshletIndex;
    }
    return a.flags < b.flags;
}

/// @brief Returns the clusters of view `viewIndex`, view bits cleared and sorted.
/// @param[in] clusters Clusters of one run.
/// @param[in] viewIndex View to keep.
/// @return The view's clusters as a single-view run would emit them.
[[nodiscard]] gp::Vector<rendercore::VisibleCluster>
    selectViewClusters(const gp::Vector<rendercore::VisibleCluster>& clusters, const gp::UInt32 viewIndex)
{
    constexpr gp::UInt32 kViewBits = rendercore::kVisibleClusterViewMask << rendercore::kVisibleClusterViewShift;
    gp::Vector<rendercore::VisibleCluster> selected{};
    for (const rendercore::VisibleCluster& cluster: clusters)
    {
        if (rendercore::getVisibleClusterViewIndex(cluster.flags) == viewIndex)
        {
            rendercore::VisibleCluster stripped = cluster;
            stripped.flags &= ~kViewBits;
            selected.pushBack(stripped);
        }
    }
    selected.sort(isClusterBefore);
    return selected;
}

/// @brief True when two sorted cluster lists hold the same records.
[[nodiscard]] bool hasSameClusters(
    const gp::Vector<rendercore::VisibleCluster>& a, const gp::Vector<rendercore::VisibleCluster>& b
) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (gp::USize i = 0u; i < a.size(); ++i)
    {
        if (a[i].instanceIndex != b[i].instanceIndex || a[i].meshletIndex != b[i].meshletIndex ||
            a[i].materialIndex != b[i].materialIndex || a[i].flags != b[i].flags)
        {
            return false;
        }
    }
    return true;
}

}   // namespace

TEST(ClusterDagViewsTest, PackedViewMatchesTheFlatCullConstants)
{
    const CullingViewParams view = makeDagView();
    const rendercore::PackedView packed = makeClusterDagPackedView(view, ClusterCullFlags::All, 1.0f, 0u);
    const ClusterCullParams flat = makeClusterCullGlobals(view, ClusterCullFlags::All, 4096u, CullPass::Pass1);
    for (UInt32 i = 0u; i < 16u; ++i)
    {
        EXPECT_FLOAT_EQ(packed.viewProj[i], flat.viewProj[i]);
        EXPECT_FLOAT_EQ(packed.hzbViewProj[i], flat.hzbViewProj[i]);
    }
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        for (UInt32 c = 0u; c < 4u; ++c)
        {
            EXPECT_FLOAT_EQ(packed.frustumPlanes[p][c], flat.frustumPlanes[p][c]);
        }
    }
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_FLOAT_EQ(packed.cameraPosition[i], flat.cameraPosition[i]);
        EXPECT_FLOAT_EQ(packed.viewportSize[i], flat.viewportSize[i]);
    }
    EXPECT_EQ(packed.cullFlags, flat.cullFlags[0]);
    EXPECT_EQ(packed.hzbMaxMip, flat.cullFlags[1]);
}

TEST(ClusterDagViewsTest, ProjectionScaleIsHalfViewportHeightOverTanHalfFov)
{
    const rendercore::PackedView packed = makeClusterDagPackedView(makeDagView(), ClusterCullFlags::None, 1.0f, 0u);
    EXPECT_NEAR(packed.lodParams[0], 1080.0f / (2.0f * 0.57735f), 1e-2f);
    EXPECT_FLOAT_EQ(packed.lodParams[1], 1.0f);
}

TEST(ClusterDagViewsTest, DegenerateProjectionFallsBackToFixedScale)
{
    CullingViewParams view = makeDagView();
    view.tanHalfFov = 0.0f;
    EXPECT_FLOAT_EQ(
        makeClusterDagPackedView(view, ClusterCullFlags::None, 1.0f, 0u).lodParams[0], kClusterDagFallbackProjScale
    );

    view = makeDagView();
    view.viewportHeight = 0u;
    EXPECT_FLOAT_EQ(
        makeClusterDagPackedView(view, ClusterCullFlags::None, 1.0f, 0u).lodParams[0], kClusterDagFallbackProjScale
    );
}

TEST(ClusterDagViewsTest, PixelErrorThresholdIsClampedToTheMinimum)
{
    const rendercore::PackedView packed = makeClusterDagPackedView(makeDagView(), ClusterCullFlags::None, 0.0f, 0u);
    EXPECT_FLOAT_EQ(packed.lodParams[1], kClusterDagMinPixelsPerEdge);
}

TEST(ClusterDagViewsTest, OnlyHzbViewsReferenceTheHzb)
{
    const rendercore::PackedView withHzb = makeClusterDagPackedView(makeDagView(), ClusterCullFlags::HZB, 1.0f, 0u);
    const rendercore::PackedView withoutHzb =
        makeClusterDagPackedView(makeDagView(), ClusterCullFlags::Frustum, 1.0f, 0u);
    EXPECT_EQ(withHzb.hzbIndex, 0u);
    EXPECT_EQ(withoutHzb.hzbIndex, rendercore::kPackedViewNoHzb);
}

TEST(ClusterDagViewsTest, ViewFlagsAreCarried)
{
    const rendercore::PackedView main =
        makeClusterDagPackedView(makeDagView(), ClusterCullFlags::None, 1.0f, rendercore::kPackedViewFlagSwRaster);
    const rendercore::PackedView cascade = makeClusterDagPackedView(makeDagView(), ClusterCullFlags::None, 1.0f, 0u);
    EXPECT_EQ(main.viewFlags, rendercore::kPackedViewFlagSwRaster);
    EXPECT_EQ(cascade.viewFlags, 0u);
}

TEST(ClusterDagViewsTest, ViewZeroKeepsTheSingleViewCountSlot)
{
    static_assert(getClusterDagViewCountSlot(0u) == kClusterCullCountSlotVisible);
    EXPECT_EQ(getClusterDagViewCountSlot(0u), kClusterCullCountSlotVisible);
    EXPECT_EQ(getClusterDagViewCountSlot(1u), kClusterCullCountSlotCount);
    EXPECT_EQ(getClusterDagViewCountSlot(kClusterDagMaxViews - 1u), kClusterDagCountSlotCount - 1u);
}

TEST(ClusterDagViewsTest, ViewCountSlotsAreDistinctAndClearOfTheSingleViewSlots)
{
    for (UInt32 a = 0u; a < kClusterDagMaxViews; ++a)
    {
        EXPECT_LT(getClusterDagViewCountSlot(a), kClusterDagCountSlotCount);
        if (a != 0u)
        {
            EXPECT_GE(getClusterDagViewCountSlot(a), kClusterCullCountSlotCount);
        }
        for (UInt32 b = a + 1u; b < kClusterDagMaxViews; ++b)
        {
            EXPECT_NE(getClusterDagViewCountSlot(a), getClusterDagViewCountSlot(b));
        }
    }
}

TEST(ClusterDagViewsTest, FartherCascadesRelaxThePixelError)
{
    static_assert(getClusterDagCascadeMaxPixelsPerEdge(2.0f, 0u) == 2.0f);
    EXPECT_FLOAT_EQ(getClusterDagCascadeMaxPixelsPerEdge(2.0f, 0u), 2.0f);
    EXPECT_FLOAT_EQ(getClusterDagCascadeMaxPixelsPerEdge(2.0f, 1u), 2.0f * (1.0f + kClusterDagCascadeErrorScaleStep));
    EXPECT_FLOAT_EQ(
        getClusterDagCascadeMaxPixelsPerEdge(2.0f, 3u), 2.0f * (1.0f + 3.0f * kClusterDagCascadeErrorScaleStep)
    );
}

/// @brief The P3.1 contract: one traversal of a main view + 4 cascade-like views (one seed, one set of dispatches)
///        emits, for every view, exactly the clusters and hardware draws a traversal of that view alone emits.
TEST(ClusterDagViewsTest, MultiViewTraversalMatchesSingleViewTraversals)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    const rhi::resource::TextureRef hzb = createSolidHzbTexture("DagHzbClear", 0.0f);
    ASSERT_TRUE(hzb.isValid());

    constexpr gp::UInt32 kViewCount = 5u;
    const ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ClusterDagGpuRunnerConfig config{};
    config.instanceCount = 2u;
    config.viewCapacity = kViewCount;
    config.queueCapacity = 1024u;
    ClusterDagGpuRunner runner(dag, config);
    ASSERT_TRUE(runner.isValid());

    // View 0 is the camera (software raster on); views 1-4 stand in for cascades: other eyes, coarser LOD, no Hi-Z,
    // hardware raster only.
    const gp::UInt32 kFrustum = static_cast<gp::UInt32>(ClusterCullFlags::Frustum);
    rendercore::PackedView views[kViewCount]{};
    views[0] = makeClusterDagTestView(math::Vector3<gp::Float32>{ 0.0f, 0.4f, 1.6f }, kFrustum, 1.0f);
    const math::Vector3<gp::Float32> cascadeEyes[kViewCount - 1u]{
        {  0.0f, 3.0f, 0.5f },
        {  2.5f, 2.5f, 0.0f },
        { -4.0f, 1.0f, 4.0f },
        {  0.0f, 9.0f, 9.0f }
    };
    for (gp::UInt32 c = 0u; c < kViewCount - 1u; ++c)
    {
        views[1u + c] = makeClusterDagTestView(cascadeEyes[c], kFrustum, getClusterDagCascadeMaxPixelsPerEdge(1.0f, c));
        views[1u + c].viewFlags = 0u;
        views[1u + c].hzbIndex = rendercore::kPackedViewNoHzb;
    }

    ClusterDagGpuRunDesc multiDesc{};
    multiDesc.views = views;
    multiDesc.viewCount = kViewCount;
    multiDesc.hzb = hzb.get();
    ClusterDagGpuRunResult multi{};
    runner.run(multiDesc, multi);
    EXPECT_EQ(multi.stats.visibleClustersDropped, 0u);
    EXPECT_EQ(multi.stats.nodeQueueStored, multi.stats.nodeQueueWriteTotal);

    gp::UInt32 totalSelected = 0u;
    for (gp::UInt32 v = 0u; v < kViewCount; ++v)
    {
        ClusterDagGpuRunDesc singleDesc{};
        singleDesc.views = &views[v];
        singleDesc.viewCount = 1u;
        singleDesc.hzb = hzb.get();
        ClusterDagGpuRunResult single{};
        runner.run(singleDesc, single);
        totalSelected += single.stats.clustersSelected;

        const gp::Vector<rendercore::VisibleCluster> expected = selectViewClusters(single.visible, 0u);
        const gp::Vector<rendercore::VisibleCluster> actual = selectViewClusters(multi.visible, v);
        EXPECT_FALSE(expected.isEmpty()) << "view " << v;
        EXPECT_TRUE(hasSameClusters(expected, actual)) << "view " << v;
        EXPECT_EQ(multi.hwCounts[v], single.hwCount) << "view " << v;
    }
    EXPECT_EQ(multi.stats.clustersSelected, totalSelected);

    // Only the software-raster view feeds the software list.
    ClusterDagGpuRunDesc mainOnly{};
    mainOnly.views = &views[0];
    mainOnly.viewCount = 1u;
    mainOnly.hzb = hzb.get();
    ClusterDagGpuRunResult mainResult{};
    runner.run(mainOnly, mainResult);
    EXPECT_EQ(multi.swCount, mainResult.swCount);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
