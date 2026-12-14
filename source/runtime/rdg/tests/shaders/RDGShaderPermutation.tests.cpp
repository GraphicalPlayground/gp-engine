// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderPermutation.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "modules/ModuleManager.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

enum class TestQualityTier : gp::Int32
{
    Low = 0,
    Medium = 1,
    High = 2,
    Count = 3
};

GP_SHADER_PERMUTATION_BOOL(DimEnableShadows, "GP_ENABLE_SHADOWS");
GP_SHADER_PERMUTATION_INT(DimCascadeCount, "GP_CASCADE_COUNT", 4);
GP_SHADER_PERMUTATION_RANGE_INT(DimFilterRadius, "GP_FILTER_RADIUS", 1, 3);
GP_SHADER_PERMUTATION_ENUM_CLASS(DimQualityTier, "GP_QUALITY_TIER", TestQualityTier);
GP_SHADER_PERMUTATION_SPARSE_INT(DimWaveSize, "GP_WAVE_SIZE", 16, 32, 64);

GP_SHADER_SPECIALIZATION_BOOL(SpecUseHzb);
GP_SHADER_SPECIALIZATION_INT(SpecCullMode, 3);
GP_SHADER_SPECIALIZATION_RANGE_INT(SpecPassIndex, 1, 2);

using EmptyDomain = ShaderPermutationDomain<>;
using SubDefineDomain = ShaderPermutationDomain<DimEnableShadows, DimQualityTier>;
using MixedDomain =
    ShaderPermutationDomain<SubDefineDomain, DimFilterRadius, DimWaveSize, SpecUseHzb, SpecCullMode, SpecPassIndex>;

static_assert(EmptyDomain::kPermutationCount == 1u);
static_assert(EmptyDomain::kCompilePermutationCount == 1u);
static_assert(EmptyDomain::kSpecializationCount == 0u);
static_assert(EmptyDomain::kSpecializationVariantCount == 1u);

static_assert(SubDefineDomain::kPermutationCount == 6u);
static_assert(SubDefineDomain::kCompilePermutationCount == 6u);
static_assert(SubDefineDomain::kSpecializationCount == 0u);

static_assert(MixedDomain::kCompilePermutationCount == 6u * 3u * 3u);
static_assert(MixedDomain::kSpecializationCount == 3u);
static_assert(MixedDomain::kSpecializationVariantCount == 2u * 3u * 2u);
static_assert(
    MixedDomain::kPermutationCount == MixedDomain::kCompilePermutationCount * MixedDomain::kSpecializationVariantCount
);

constexpr bool verifyConstexprDomainRoundTrip() noexcept
{
    SubDefineDomain domain{};
    domain.set<DimEnableShadows>(true);
    domain.set<DimQualityTier>(TestQualityTier::High);
    const gp::UInt32 id = domain.toPermutationId();
    const SubDefineDomain decoded = SubDefineDomain::fromPermutationId(id);
    return (decoded == domain) && decoded.get<DimEnableShadows>() &&
           (decoded.get<DimQualityTier>() == TestQualityTier::High);
}

static_assert(verifyConstexprDomainRoundTrip(), "Constexpr ShaderPermutationDomain round-trip failed.");

class RDGShaderPermutationRegistryTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        ASSERT_TRUE(rhi::initNullRHI(m_moduleManager));
    }

    virtual void TearDown() override
    {
        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
    }
};

}   // namespace

TEST(RDGShaderPermutationTest, BijectiveRoundTripCoversEveryPermutationId)
{
    for (gp::UInt32 id = 0u; id < MixedDomain::kPermutationCount; ++id)
    {
        const MixedDomain decoded = MixedDomain::fromPermutationId(id);
        EXPECT_EQ(decoded.toPermutationId(), id);
        EXPECT_LT(decoded.toCompilePermutationId(), MixedDomain::kCompilePermutationCount);
        EXPECT_LT(decoded.toSpecializationId(), MixedDomain::kSpecializationVariantCount);
    }
}

TEST(RDGShaderPermutationTest, CollectDefinesAndSpecializationConstantsPreserveOrderAndSeparation)
{
    SubDefineDomain sub{};
    sub.set<DimEnableShadows>(true);
    sub.set<DimQualityTier>(TestQualityTier::Medium);

    MixedDomain domain{};
    domain.set<SubDefineDomain>(sub);
    domain.set<DimFilterRadius>(3);
    domain.set<DimWaveSize>(64);
    domain.set<SpecUseHzb>(true);
    domain.set<SpecCullMode>(2);
    domain.set<SpecPassIndex>(2);

    gp::Vector<ShaderDefine> defines{};
    domain.collectDefines(defines);
    ASSERT_EQ(defines.size(), 4u);
    EXPECT_EQ(gp::StringView(defines[0].name), gp::StringView("GP_ENABLE_SHADOWS"));
    EXPECT_EQ(defines[0].value, 1);
    EXPECT_EQ(gp::StringView(defines[1].name), gp::StringView("GP_QUALITY_TIER"));
    EXPECT_EQ(defines[1].value, 1);
    EXPECT_EQ(gp::StringView(defines[2].name), gp::StringView("GP_FILTER_RADIUS"));
    EXPECT_EQ(defines[2].value, 3);
    EXPECT_EQ(gp::StringView(defines[3].name), gp::StringView("GP_WAVE_SIZE"));
    EXPECT_EQ(defines[3].value, 64);

    rhi::shader::SpecializationContainer constants{};
    domain.collectSpecializationConstants(constants);
    ASSERT_EQ(constants.size(), 3u);
    EXPECT_EQ(constants[0], 1u);
    EXPECT_EQ(constants[1], 2u);
    EXPECT_EQ(constants[2], 2u);

    // Changing only specialization dimensions keeps the compile-time permutation ID unchanged.
    MixedDomain otherSpec = domain;
    otherSpec.set<SpecUseHzb>(false);
    otherSpec.set<SpecCullMode>(0);
    EXPECT_EQ(otherSpec.toCompilePermutationId(), domain.toCompilePermutationId());
    EXPECT_NE(otherSpec.toSpecializationId(), domain.toSpecializationId());
}

TEST_F(RDGShaderPermutationRegistryTest, BoundedPermutationSetsRegisterLookupAndList)
{
    RuntimeShaderRegistry registry{};

    EXPECT_FALSE(registry.registerPermutationSet("Empty", 0u).isValid());
    EXPECT_FALSE(registry.registerPermutationSet("TooLarge", kMaxShaderPermutationsPerSet + 1u).isValid());

    const ShaderPermutationSetHandle set = registry.registerPermutationDomain<SubDefineDomain>("TestShadows");
    ASSERT_TRUE(set.isValid());
    EXPECT_EQ(registry.getPermutationSetCount(), 1u);

    const ShaderAssetHandle cs0 =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, rhi::shader::ShaderHash{ 1u, 1u }, {});
    const ShaderAssetHandle cs1 =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, rhi::shader::ShaderHash{ 2u, 2u }, {});
    ASSERT_TRUE(cs0.isValid() && cs1.isValid());

    SubDefineDomain d0{};
    d0.set<DimEnableShadows>(false);
    d0.set<DimQualityTier>(TestQualityTier::Low);

    SubDefineDomain d1{};
    d1.set<DimEnableShadows>(true);
    d1.set<DimQualityTier>(TestQualityTier::High);

    EXPECT_TRUE(registry.setPermutationShader(set, d0, cs0));
    EXPECT_TRUE(registry.setPermutationShader(set, d1, cs1));
    EXPECT_FALSE(registry.setPermutationShader(set, SubDefineDomain::kCompilePermutationCount, cs0));
    EXPECT_EQ(registry.getPermutationShader(set, d0), cs0);
    EXPECT_EQ(registry.getPermutationShader(set, d1), cs1);

    ShaderPermutationSetInfo info{};
    ASSERT_TRUE(registry.getPermutationSetInfo(set, info));
    EXPECT_EQ(info.handle, set);
    EXPECT_EQ(info.debugName, gp::StringView("TestShadows"));
    EXPECT_EQ(info.totalPermutations, SubDefineDomain::kCompilePermutationCount);
    EXPECT_EQ(info.populatedPermutations, 2u);

    gp::Vector<ShaderPermutationSetInfo> listed{};
    registry.listPermutationSets(listed);
    ASSERT_EQ(listed.size(), 1u);
    EXPECT_EQ(listed[0].debugName, gp::StringView("TestShadows"));
    EXPECT_EQ(listed[0].totalPermutations, 6u);
    EXPECT_EQ(listed[0].populatedPermutations, 2u);

    // Clearing a slot decrements the populated counter.
    EXPECT_TRUE(registry.setPermutationShader(set, d0, ShaderAssetHandle::invalid()));
    ASSERT_TRUE(registry.getPermutationSetInfo(set, info));
    EXPECT_EQ(info.populatedPermutations, 1u);

    EXPECT_TRUE(registry.unregisterPermutationSet(set));
    EXPECT_EQ(registry.getPermutationSetCount(), 0u);
    EXPECT_FALSE(registry.getPermutationSetInfo(set, info));
}

TEST_F(RDGShaderPermutationRegistryTest, SpecializedComputePipelinesRebuildOnShaderHotReload)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache cache(registry);

    const ShaderAssetHandle cs =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, rhi::shader::ShaderHash{ 10u, 1u }, {});
    ASSERT_TRUE(cs.isValid());

    const gp::Array<rhi::shader::SpecializationKey, 2u> specA{ 1u, 0u };
    const gp::Array<rhi::shader::SpecializationKey, 2u> specB{ 0u, 1u };
    const PipelineHandle pipeA =
        cache.registerComputePipeline(cs, rhi::shader::SpecializationView(specA.data(), specA.size()));
    const PipelineHandle pipeB =
        cache.registerComputePipeline(cs, rhi::shader::SpecializationView(specB.data(), specB.size()));
    ASSERT_TRUE(pipeA.isValid() && pipeB.isValid());
    EXPECT_NE(pipeA, pipeB);

    EXPECT_NE(cache.resolveComputePipeline(pipeA), nullptr);
    EXPECT_NE(cache.resolveComputePipeline(pipeB), nullptr);
    EXPECT_EQ(cache.getBuildCount(), 2ULL);

    ASSERT_TRUE(registry.replaceShader(cs, {}, rhi::shader::ShaderHash{ 10u, 2u }, {}));
    EXPECT_TRUE(cache.isStale(pipeA));
    EXPECT_TRUE(cache.isStale(pipeB));
    EXPECT_NE(cache.resolveComputePipeline(pipeA), nullptr);
    EXPECT_NE(cache.resolveComputePipeline(pipeB), nullptr);
    EXPECT_EQ(cache.getBuildCount(), 4ULL);
}

}   // namespace gp::rdg::tests
