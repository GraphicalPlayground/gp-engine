// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagPermutations.hpp"
#include "../support/ClusterDagGpuRunner.hpp"
#include "../support/CubeSphereClusterDag.hpp"
#include "../support/RendererTestRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "validation/ValidationRHI.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(ClusterDagPermutationsTest, DomainIsBoundedAndEmitsOrderedSpecializationConstants)
{
    EXPECT_EQ(ClusterDagTraverseDomain::kCompilePermutationCount, 1u);
    EXPECT_EQ(ClusterDagTraverseDomain::kSpecializationCount, 8u);
    EXPECT_EQ(ClusterDagTraverseDomain::kSpecializationVariantCount, 256u);

    rendercore::PackedView view{};
    view.cullFlags =
        static_cast<gp::UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::HZB | ClusterCullFlags::PageStreaming);

    const ClusterDagTraverseDomain pass1 = makeClusterDagTraverseDomain(&view, 1u, CullPass::Pass1);
    EXPECT_TRUE(pass1.get<ClusterDagSpecFrustum>());
    EXPECT_FALSE(pass1.get<ClusterDagSpecNormalCone>());
    EXPECT_TRUE(pass1.get<ClusterDagSpecHzb>());
    EXPECT_FALSE(pass1.get<ClusterDagSpecSubpixel>());
    EXPECT_FALSE(pass1.get<ClusterDagSpecSplitSwRaster>());
    EXPECT_TRUE(pass1.get<ClusterDagSpecPageStreaming>());
    EXPECT_FALSE(pass1.get<ClusterDagSpecPerViewCullFlags>());
    EXPECT_FALSE(pass1.get<ClusterDagSpecIsPass2>());

    rhi::shader::SpecializationContainer constants{};
    pass1.collectSpecializationConstants(constants);
    ASSERT_EQ(constants.size(), 8u);
    EXPECT_EQ(constants[0], 1u);   // Frustum
    EXPECT_EQ(constants[1], 0u);   // NormalCone
    EXPECT_EQ(constants[2], 1u);   // HZB
    EXPECT_EQ(constants[3], 0u);   // Subpixel
    EXPECT_EQ(constants[4], 0u);   // SplitSwRaster
    EXPECT_EQ(constants[5], 1u);   // PageStreaming
    EXPECT_EQ(constants[6], 0u);   // PerViewCullFlags (single view -> folded out)
    EXPECT_EQ(constants[7], 0u);   // IsPass2

    const ClusterDagTraverseDomain pass2 = makeClusterDagTraverseDomain(&view, 1u, CullPass::Pass2);
    EXPECT_TRUE(pass2.get<ClusterDagSpecIsPass2>());
    EXPECT_NE(pass1.toSpecializationId(), pass2.toSpecializationId());
}

TEST(ClusterDagPermutationsTest, MultiViewHomogeneousFoldsFlagsWhileHeterogeneousEnablesPerViewMask)
{
    rendercore::PackedView views[2]{};
    views[0].cullFlags = static_cast<gp::UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::NormalCone);
    views[1].cullFlags = views[0].cullFlags;

    const ClusterDagTraverseDomain homogeneous = makeClusterDagTraverseDomain(views, 2u, CullPass::Pass1);
    EXPECT_FALSE(homogeneous.get<ClusterDagSpecPerViewCullFlags>());
    EXPECT_TRUE(homogeneous.get<ClusterDagSpecFrustum>());
    EXPECT_TRUE(homogeneous.get<ClusterDagSpecNormalCone>());
    EXPECT_FALSE(homogeneous.get<ClusterDagSpecHzb>());

    views[1].cullFlags = static_cast<gp::UInt32>(ClusterCullFlags::Frustum);
    const ClusterDagTraverseDomain heterogeneous = makeClusterDagTraverseDomain(views, 2u, CullPass::Pass1);
    EXPECT_TRUE(heterogeneous.get<ClusterDagSpecPerViewCullFlags>());
    EXPECT_TRUE(heterogeneous.get<ClusterDagSpecFrustum>());
    EXPECT_TRUE(heterogeneous.get<ClusterDagSpecNormalCone>());
    EXPECT_FALSE(heterogeneous.get<ClusterDagSpecHzb>());
    EXPECT_FALSE(heterogeneous.get<ClusterDagSpecPageStreaming>());
}

TEST(ClusterDagPermutationsTest, SpecializedCullFlagsAndHeterogeneousMultiViewMatchOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const rhi::resource::TextureRef hzbOccluded = createSolidHzbTexture("DagSpecHzbOccluded", 0.95f);
    ASSERT_TRUE(hzbOccluded.isValid());

    const ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ClusterDagGpuRunnerConfig config{};
    config.viewCapacity = 2u;
    config.queueCapacity = 512u;
    ClusterDagGpuRunner runner(dag, config);
    ASSERT_TRUE(runner.isValid());

    // 1. Homogeneous specialization: HZB off vs HZB on with a fully-occluding HZB.
    const math::Vector3<gp::Float32> eye{ 0.0f, 0.0f, 20.0f };
    ClusterDagGpuRunDesc noCullDesc{};
    noCullDesc.eye = eye;
    noCullDesc.cullFlags = static_cast<gp::UInt32>(ClusterCullFlags::None);
    noCullDesc.hzb = hzbOccluded.get();
    ClusterDagGpuRunResult noCullResult{};
    runner.run(noCullDesc, noCullResult);
    EXPECT_GT(noCullResult.stats.clustersSelected, 0u);
    EXPECT_EQ(noCullResult.stats.nodesHzbCulled, 0u);

    ClusterDagGpuRunDesc hzbDesc = noCullDesc;
    hzbDesc.cullFlags = static_cast<gp::UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::HZB);
    ClusterDagGpuRunResult hzbResult{};
    runner.run(hzbDesc, hzbResult);
    EXPECT_EQ(hzbResult.stats.clustersSelected, 0u);
    EXPECT_GT(hzbResult.stats.nodesHzbCulled + hzbResult.stats.clustersCulled, 0u);

    // 2. Heterogeneous multi-view: view 0 has HZB enabled (occluded), view 1 has Frustum only (visible).
    rendercore::PackedView views[2]{};
    views[0] =
        makeClusterDagTestView(eye, static_cast<gp::UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::HZB), 1.0f);
    views[1] = makeClusterDagTestView(eye, static_cast<gp::UInt32>(ClusterCullFlags::Frustum), 1.0f);
    views[1].viewFlags = 0u;
    views[1].hzbIndex = rendercore::kPackedViewNoHzb;

    ClusterDagGpuRunDesc heteroDesc{};
    heteroDesc.views = views;
    heteroDesc.viewCount = 2u;
    heteroDesc.hzb = hzbOccluded.get();
    ClusterDagGpuRunResult heteroResult{};
    runner.run(heteroDesc, heteroResult);

    EXPECT_EQ(heteroResult.hwCounts[0], 0u);
    EXPECT_GT(heteroResult.hwCounts[1], 0u);
    EXPECT_EQ(heteroResult.hwCounts[1], noCullResult.stats.clustersSelected);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
