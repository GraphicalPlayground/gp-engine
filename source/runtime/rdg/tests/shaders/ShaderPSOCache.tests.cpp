// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "modules/ModuleManager.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/PixelShader.hpp"   // IWYU pragma: keep
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shaders/VertexShader.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

class ShaderPSOCacheTest : public ::testing::Test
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

TEST_F(ShaderPSOCacheTest, ShaderSwapBumpsGenerationAndDefersOldShaderToDeletionQueue)
{
    RuntimeShaderRegistry registry{};
    const ShaderAssetHandle handle =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, rhi::shader::ShaderHash{ 1u, 1u }, {});
    ASSERT_TRUE(handle.isValid());
    EXPECT_EQ(registry.getGeneration(handle), 1u);
    EXPECT_NE(registry.getShaderAs<rhi::shader::ComputeShader>(handle), nullptr);
    EXPECT_EQ(registry.getShaderAs<rhi::shader::VertexShader>(handle), nullptr);

    rhi::shader::Shader* const oldShader = registry.getShader(handle);
    ASSERT_TRUE(registry.replaceShader(handle, {}, rhi::shader::ShaderHash{ 2u, 2u }, {}));
    EXPECT_EQ(registry.getGeneration(handle), 2u);
    EXPECT_NE(registry.getShader(handle), oldShader);
    // clang-format off
    EXPECT_EQ(registry.getShader(handle)->getHash(), (rhi::shader::ShaderHash{ 2u, 2u }));
    // clang-format on

    // The old shader is not destroyed on the spot: it waits in the deletion queue for frames in flight.
    EXPECT_TRUE(oldShader->isMarkedForDelete());
    rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);

    EXPECT_TRUE(registry.unregisterShader(handle));
    EXPECT_EQ(registry.getGeneration(handle), 0u);
    EXPECT_FALSE(registry.replaceShader(handle, {}, {}, {}));
}

TEST_F(ShaderPSOCacheTest, BindingTableFollowsTheShaderThroughSwapsAndStaleHandles)
{
    RuntimeShaderRegistry registry{};
    RDGShaderBindingTable v1{};
    ASSERT_TRUE(v1.addBinding(RDGShaderBinding{ hashShaderParameterName("gInput"), 0u, 1u, 1u, {} }));
    const ShaderAssetHandle handle =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, rhi::shader::ShaderHash{ 1u, 1u }, v1);
    ASSERT_TRUE(handle.isValid());

    const RDGShaderBindingTable* table = registry.getBindingTable(handle);
    ASSERT_NE(table, nullptr);
    ASSERT_EQ(table->getBindingCount(), 1u);
    EXPECT_EQ(table->getBindings()[0].binding, 1u);

    // A hot reload may move or strip bindings: the swap publishes the new table with the new shader.
    RDGShaderBindingTable v2{};
    ASSERT_TRUE(v2.addBinding(RDGShaderBinding{ hashShaderParameterName("gInput"), 0u, 3u, 1u, {} }));
    ASSERT_TRUE(v2.addBinding(RDGShaderBinding{ hashShaderParameterName("gOutput"), 0u, 4u, 1u, {} }));
    ASSERT_TRUE(registry.replaceShader(handle, {}, rhi::shader::ShaderHash{ 2u, 2u }, v2));
    table = registry.getBindingTable(handle);
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->getBindingCount(), 2u);
    const RDGShaderBinding* const input = table->findByHash(hashShaderParameterName("gInput"));
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->binding, 3u);

    EXPECT_EQ(registry.getBindingTable(ShaderAssetHandle{}), nullptr);
    EXPECT_TRUE(registry.unregisterShader(handle));
    EXPECT_EQ(registry.getBindingTable(handle), nullptr);
    rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
}

TEST_F(ShaderPSOCacheTest, DependentPipelinesRebuildLazilyOnNextResolve)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache cache(registry);

    const ShaderAssetHandle cs = registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, {});
    const ShaderAssetHandle vs = registry.registerShader(rhi::shader::ShaderFrequency::Vertex, {}, {}, {});
    const ShaderAssetHandle ps = registry.registerShader(rhi::shader::ShaderFrequency::Pixel, {}, {}, {});
    ASSERT_TRUE(cs.isValid() && vs.isValid() && ps.isValid());

    const PipelineHandle computePipeline = cache.registerComputePipeline(cs);
    const PipelineHandle graphicsPipeline = cache.registerGraphicsPipeline({}, vs, ps);
    EXPECT_EQ(cache.getBuildCount(), 0ULL);

    rhi::pipeline::ComputePipelineState* const computeV1 = cache.resolveComputePipeline(computePipeline);
    rhi::pipeline::GraphicsPipelineState* const graphicsV1 = cache.resolveGraphicsPipeline(graphicsPipeline);
    ASSERT_NE(computeV1, nullptr);
    ASSERT_NE(graphicsV1, nullptr);
    EXPECT_EQ(cache.getBuildCount(), 2ULL);
    EXPECT_EQ(cache.resolveGraphicsPipeline(computePipeline), nullptr);

    // A clean resolve is a lookup.
    EXPECT_EQ(cache.resolveComputePipeline(computePipeline), computeV1);
    EXPECT_EQ(cache.getBuildCount(), 2ULL);

    // Swapping the pixel shader marks only the graphics pipeline stale; nothing is built until it is resolved.
    ASSERT_TRUE(registry.replaceShader(ps, {}, rhi::shader::ShaderHash{ 7u, 7u }, {}));
    EXPECT_TRUE(cache.isStale(graphicsPipeline));
    EXPECT_FALSE(cache.isStale(computePipeline));
    EXPECT_EQ(cache.getBuildCount(), 2ULL);

    rhi::pipeline::GraphicsPipelineState* const graphicsV2 = cache.resolveGraphicsPipeline(graphicsPipeline);
    ASSERT_NE(graphicsV2, nullptr);
    EXPECT_NE(graphicsV2, graphicsV1);
    EXPECT_FALSE(cache.isStale(graphicsPipeline));
    EXPECT_EQ(cache.getBuildCount(), 3ULL);
    EXPECT_EQ(cache.resolveComputePipeline(computePipeline), computeV1);

    // A removed shader cannot rebuild: the last-known-good pipeline stays, and the failure is not retried.
    EXPECT_TRUE(registry.unregisterShader(cs));
    EXPECT_EQ(cache.resolveComputePipeline(computePipeline), computeV1);
    EXPECT_EQ(cache.resolveComputePipeline(computePipeline), computeV1);
    EXPECT_EQ(cache.getBuildCount(), 4ULL);

    EXPECT_TRUE(cache.unregisterPipeline(graphicsPipeline));
    EXPECT_EQ(cache.resolveGraphicsPipeline(graphicsPipeline), nullptr);
    EXPECT_EQ(cache.getPipelineCount(), 1u);
}

}   // namespace gp::rdg::tests
