// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "../support/ClusterDagGpuRunner.hpp"
#include "../support/CubeSphereClusterDag.hpp"
#include "../support/RendererTestRHI.hpp"
#include "debug/GpuMessageDispatcher.hpp"
#include "debug/GpuOverflowReporter.hpp"
#include "maths/vector/Vector3.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

constexpr gp::UInt32 kInstanceCount = 8u;
constexpr gp::UInt32 kRootClusterIndex = 126u;   ///< The single cluster of root group 31.
const Vec3 kMixedLodEye{ 0.0f, 1.35f, 0.25f };   ///< Leaves on the near pole, coarse clusters on the far one.
constexpr gp::Float32 kMixedLodThreshold = 14.0f;

/// @brief Returns true when `clusters` holds the root cluster.
[[nodiscard]] bool hasRootCluster(const gp::Vector<rendercore::VisibleCluster>& clusters) noexcept
{
    for (const rendercore::VisibleCluster& cluster: clusters)
    {
        if (cluster.meshletIndex == kRootClusterIndex)
        {
            return true;
        }
    }
    return false;
}

/// @brief Runs one pass-1 traversal of `kInstanceCount` cube spheres with no culling.
void runInstances(
    const ProceduralCubeSphereDag& dag,
    const ClusterDagGpuRunnerConfig& config,
    rhi::resource::Texture* const hzb,
    const Vec3& eye,
    const gp::Float32 pixelThreshold,
    ClusterDagGpuRunResult& outResult
)
{
    ClusterDagGpuRunner runner(dag, config);
    ASSERT_TRUE(runner.isValid());
    ClusterDagGpuRunDesc desc{};
    desc.eye = eye;
    desc.pixelThreshold = pixelThreshold;
    desc.hzb = hzb;
    runner.run(desc, outResult);
}

/// @brief Routes the GPU messages of one run through the overflow reporter, as the renderer does a few frames later.
/// @param[in] messages Read-back message buffer of the run.
/// @param[out] outReporter Reporter receiving the overflow messages.
/// @return What the dispatch did.
GpuMessageDispatchStats reportOverflows(const gp::Vector<gp::UInt32>& messages, GpuOverflowReporter& outReporter)
{
    GpuMessageDispatcher dispatcher{};
    EXPECT_TRUE(outReporter.registerHandlers(dispatcher));
    return dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(messages.data(), messages.size()));
}

}   // namespace

/// @brief A 16-item queue overflows on 8 instances of a 4-level BVH; every instance still covers its whole surface,
///        either with its crack-free fine cut or with the root cluster the overflow falls back to.
TEST(ClusterDagTraversalTest, QueueOverflowFallsBackToRootClusterWithoutHoles)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    const rhi::resource::TextureRef hzb = createSolidHzbTexture("DagHzbClear", 0.0f);
    ASSERT_TRUE(hzb.isValid());

    ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ClusterDagGpuRunnerConfig config{};
    config.instanceCount = kInstanceCount;
    config.visibleCapacity = 1024u;
    config.rootNodeIndex = deepenCubeSphereDagBvh(dag, 1u);

    // Reference: a queue large enough for every node gives each instance a crack-free fine cut.
    ClusterDagGpuRunResult reference{};
    runInstances(dag, config, hzb.get(), kMixedLodEye, kMixedLodThreshold, reference);
    EXPECT_EQ(reference.stats.nodeQueueWriteTotal, reference.stats.nodeQueueStored);
    EXPECT_EQ(reference.stats.visibleClustersDropped, 0u);
    GpuOverflowReporter referenceReporter{};
    EXPECT_EQ(reportOverflows(reference.messages, referenceReporter).delivered, 0u);
    for (gp::UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        const gp::Vector<rendercore::VisibleCluster> clusters = filterVisibleClusters(reference.visible, i);
        EXPECT_EQ(countBoundaryCracks(dag, clusters), 0u) << "instance " << i;
        EXPECT_FALSE(hasRootCluster(clusters)) << "instance " << i;
    }

    config.queueCapacity = 16u;
    ClusterDagGpuRunResult bounded{};
    runInstances(dag, config, hzb.get(), kMixedLodEye, kMixedLodThreshold, bounded);
    EXPECT_GT(bounded.stats.nodeQueueWriteTotal, bounded.stats.nodeQueueStored);
    EXPECT_EQ(bounded.stats.visibleClustersDropped, 0u);
    gp::UInt32 fallbackInstances = 0u;
    for (gp::UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        const gp::Vector<rendercore::VisibleCluster> clusters = filterVisibleClusters(bounded.visible, i);
        const bool hasRoot = hasRootCluster(clusters);
        fallbackInstances += hasRoot ? 1u : 0u;
        EXPECT_TRUE(hasRoot || countBoundaryCracks(dag, clusters) == 0u) << "instance " << i << " has a hole";
    }
    EXPECT_GT(fallbackInstances, 0u);

    // Every overflowing group raised it, but the once-per-frame latch sends one message.
    GpuOverflowReporter reporter{};
    EXPECT_EQ(reportOverflows(bounded.messages, reporter).delivered, 1u);
    EXPECT_EQ(reporter.getReportCount(GpuMessageId::ClusterDagNodeQueueOverflow), 1u);
    EXPECT_EQ(reporter.getLoggedCount(), 1u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief A BVH deeper than `kClusterDagMaxBfsDepth` stops at the last dispatch and emits the root cluster, once per
///        instance, instead of dropping the unvisited subtree.
TEST(ClusterDagTraversalTest, BvhDeeperThanMaxDepthEmitsRootClusterOnLastDispatch)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    const rhi::resource::TextureRef hzb = createSolidHzbTexture("DagHzbClear", 0.0f);
    ASSERT_TRUE(hzb.isValid());

    ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ClusterDagGpuRunnerConfig config{};
    config.instanceCount = kInstanceCount;
    config.rootNodeIndex = deepenCubeSphereDagBvh(dag, kClusterDagMaxBfsDepth - 2u);   // Depth 13.

    ClusterDagGpuRunResult result{};
    runInstances(dag, config, hzb.get(), kMixedLodEye, kMixedLodThreshold, result);
    EXPECT_EQ(result.stats.nodeQueueWriteTotal, result.stats.nodeQueueStored);
    ASSERT_EQ(result.visible.size(), kInstanceCount);
    for (gp::UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        const gp::Vector<rendercore::VisibleCluster> clusters = filterVisibleClusters(result.visible, i);
        ASSERT_EQ(clusters.size(), 1u) << "instance " << i;
        EXPECT_EQ(clusters[0u].meshletIndex, kRootClusterIndex) << "instance " << i;
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief A full visible-cluster list counts every cluster it could not store in `visibleClustersDropped`.
TEST(ClusterDagTraversalTest, FullVisibleListCountsDroppedClusters)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    const rhi::resource::TextureRef hzb = createSolidHzbTexture("DagHzbClear", 0.0f);
    ASSERT_TRUE(hzb.isValid());

    const ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ClusterDagGpuRunnerConfig config{};
    config.instanceCount = kInstanceCount;
    config.visibleCapacity = 4u;

    // The far camera selects one root cluster per instance: 8 emits into 4 slots.
    ClusterDagGpuRunResult result{};
    runInstances(dag, config, hzb.get(), Vec3{ 0.0f, 0.0f, 400.0f }, 1.0f, result);
    EXPECT_EQ(result.stats.clustersSelected, kInstanceCount);
    EXPECT_EQ(result.stats.visibleClustersDropped, kInstanceCount - config.visibleCapacity);
    EXPECT_EQ(result.visible.size(), config.visibleCapacity);
    GpuOverflowReporter reporter{};
    EXPECT_EQ(reportOverflows(result.messages, reporter).delivered, 1u);
    EXPECT_EQ(reporter.getReportCount(GpuMessageId::ClusterDagVisibleClusterOverflow), 1u);
    EXPECT_EQ(reporter.getLoggedCount(), 1u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

namespace
{

/// @brief A DAG view: 1080p, 60 degrees vertical FOV, 10-mip Hi-Z.
[[nodiscard]] CullingViewParams makeDagTraverseView() noexcept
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

}   // namespace

TEST(ClusterDagTraverseParamsTest, PacksViewLikeTheFlatCull)
{
    const CullingViewParams view = makeDagTraverseView();
    const ClusterDagTraverseParams params =
        makeClusterDagTraverseParams(view, ClusterCullFlags::All, 1.0f, 512u, 3u, 4096u, CullPass::Pass1);
    const ClusterCullParams flat = makeClusterCullGlobals(view, ClusterCullFlags::All, 4096u, CullPass::Pass1);
    for (UInt32 i = 0u; i < 16u; ++i)
    {
        EXPECT_FLOAT_EQ(params.viewProj[i], flat.viewProj[i]);
        EXPECT_FLOAT_EQ(params.hzbViewProj[i], flat.hzbViewProj[i]);
    }
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        for (UInt32 c = 0u; c < 4u; ++c)
        {
            EXPECT_FLOAT_EQ(params.frustumPlanes[p][c], flat.frustumPlanes[p][c]);
        }
    }
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_FLOAT_EQ(params.cameraPosition[i], flat.cameraPosition[i]);
        EXPECT_FLOAT_EQ(params.viewportSize[i], flat.viewportSize[i]);
        EXPECT_EQ(params.cullFlags[i], flat.cullFlags[i]);
    }
}

TEST(ClusterDagTraverseParamsTest, ProjectionScaleIsHalfViewportHeightOverTanHalfFov)
{
    const ClusterDagTraverseParams params = makeClusterDagTraverseParams(
        makeDagTraverseView(), ClusterCullFlags::None, 1.0f, 512u, 3u, 4096u, CullPass::Pass1
    );
    EXPECT_NEAR(params.lodParams[0], 1080.0f / (2.0f * 0.57735f), 1e-2f);
    EXPECT_FLOAT_EQ(params.lodParams[1], 1.0f);
}

TEST(ClusterDagTraverseParamsTest, DegenerateProjectionFallsBackToFixedScale)
{
    CullingViewParams view = makeDagTraverseView();
    view.tanHalfFov = 0.0f;
    const ClusterDagTraverseParams noFov =
        makeClusterDagTraverseParams(view, ClusterCullFlags::None, 1.0f, 512u, 3u, 4096u, CullPass::Pass1);
    EXPECT_FLOAT_EQ(noFov.lodParams[0], kClusterDagFallbackProjScale);

    view = makeDagTraverseView();
    view.viewportHeight = 0u;
    const ClusterDagTraverseParams noViewport =
        makeClusterDagTraverseParams(view, ClusterCullFlags::None, 1.0f, 512u, 3u, 4096u, CullPass::Pass1);
    EXPECT_FLOAT_EQ(noViewport.lodParams[0], kClusterDagFallbackProjScale);
}

TEST(ClusterDagTraverseParamsTest, PixelErrorThresholdIsClampedToTheMinimum)
{
    const ClusterDagTraverseParams params = makeClusterDagTraverseParams(
        makeDagTraverseView(), ClusterCullFlags::None, 0.0f, 512u, 3u, 4096u, CullPass::Pass1
    );
    EXPECT_FLOAT_EQ(params.lodParams[1], kClusterDagMinPixelsPerEdge);
}

TEST(ClusterDagTraverseParamsTest, QueueLimitsAndPassAreCarried)
{
    const ClusterDagTraverseParams pass2 = makeClusterDagTraverseParams(
        makeDagTraverseView(), ClusterCullFlags::HZB, 2.0f, 512u, 3u, 4096u, CullPass::Pass2
    );
    EXPECT_EQ(pass2.queueLimits[0], 512u);
    EXPECT_EQ(pass2.queueLimits[1], 3u);
    EXPECT_EQ(pass2.queueLimits[2], 0u);
    EXPECT_EQ(pass2.queueLimits[3], 0u);
    EXPECT_EQ(pass2.cullFlags[0], static_cast<UInt32>(ClusterCullFlags::HZB));
    EXPECT_EQ(pass2.cullFlags[2], 4096u);
    EXPECT_EQ(pass2.cullFlags[3], 1u);
}

}   // namespace gp::renderer::tests
