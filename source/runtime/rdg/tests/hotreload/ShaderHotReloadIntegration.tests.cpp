// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/IShaderReloadBridge.hpp"
#include "modules/ModuleManager.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

/// @brief Bridge replaying scripted events, standing in for the shader compiler's reload manager.
class MockShaderReloadBridge final : public IShaderReloadBridge
{
public:
    gp::Vector<ShaderReloadEvent> pendingEvents{};
    gp::Vector<ShaderReloadError> pendingErrors{};
    gp::UInt64 lastTimestampNs{ 0ULL };
    gp::UInt32 tickCount{ 0u };

    /// @copydoc IShaderReloadBridge::tick()
    virtual void tick(const gp::UInt64 timestampNs) noexcept override
    {
        lastTimestampNs = timestampNs;
        ++tickCount;
    }

    /// @copydoc IShaderReloadBridge::pollReloadEvents()
    virtual void pollReloadEvents(gp::Vector<ShaderReloadEvent>& outEvents) noexcept override
    {
        for (const ShaderReloadEvent& event: pendingEvents)
        {
            outEvents.pushBack(event);
        }
        pendingEvents.clear();
    }

    /// @copydoc IShaderReloadBridge::pollErrorEvents()
    virtual void pollErrorEvents(gp::Vector<ShaderReloadError>& outErrors) noexcept override
    {
        for (const ShaderReloadError& error: pendingErrors)
        {
            outErrors.pushBack(error);
        }
        pendingErrors.clear();
    }
};

class ShaderHotReloadIntegrationTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    RDGHost m_host;

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        ASSERT_TRUE(rhi::initNullRHI(m_moduleManager));
        RDGHostDesc desc{};
        desc.createViewport = false;
        ASSERT_TRUE(m_host.initialize(desc));
    }

    virtual void TearDown() override
    {
        m_host.shutdown();
        if (rhi::hasValidDynamicRHI())
        {
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
    }
};

}   // namespace

TEST_F(ShaderHotReloadIntegrationTest, ReloadEventSwapsShaderAndInvalidatesDependentPipeline)
{
    RuntimeShaderRegistry& registry = m_host.getShaderRegistry();
    RuntimePSOCache& cache = m_host.getPSOCache();
    const ShaderAssetHandle cs = registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, {});
    const PipelineHandle pipeline = cache.registerComputePipeline(cs);
    rhi::pipeline::ComputePipelineState* const before = cache.resolveComputePipeline(pipeline);
    ASSERT_NE(before, nullptr);

    MockShaderReloadBridge bridge{};
    m_host.setShaderReloadBridge(&bridge);
    EXPECT_EQ(m_host.tickHotReload(10ULL), 0u) << "Nothing pending.";

    const gp::UInt8 bytecode[4]{ 1u, 2u, 3u, 4u };
    bridge.pendingEvents.pushBack(
        ShaderReloadEvent{
          cs, gp::ConstVectorView<gp::UInt8>(bytecode, 4u), { 9u, 9u }
    }
    );
    EXPECT_EQ(m_host.tickHotReload(20ULL), 1u);
    EXPECT_EQ(bridge.lastTimestampNs, 20ULL);
    EXPECT_EQ(bridge.tickCount, 2u);
    EXPECT_EQ(registry.getGeneration(cs), 2u);
    // clang-format off
    EXPECT_EQ(registry.getShader(cs)->getHash(), (rhi::shader::ShaderHash{ 9u, 9u }));
    // clang-format on

    EXPECT_TRUE(cache.isStale(pipeline));
    rhi::pipeline::ComputePipelineState* const after = cache.resolveComputePipeline(pipeline);
    ASSERT_NE(after, nullptr);
    EXPECT_NE(after, before);

    // A frame still runs normally after the swap.
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr));
    m_host.setShaderReloadBridge(nullptr);
}

TEST_F(ShaderHotReloadIntegrationTest, ErrorEventAndUnswappableEventPreserveLastKnownGoodShader)
{
    RuntimeShaderRegistry& registry = m_host.getShaderRegistry();
    const ShaderAssetHandle vs = registry.registerShader(rhi::shader::ShaderFrequency::Vertex, {}, { 1u, 1u }, {});
    rhi::shader::Shader* const original = registry.getShader(vs);
    ASSERT_NE(original, nullptr);

    MockShaderReloadBridge bridge{};
    m_host.setShaderReloadBridge(&bridge);
    bridge.pendingErrors.pushBack(ShaderReloadError{ vs, "error: unexpected token" });
    // An event naming a shader that no longer exists cannot be swapped either.
    const ShaderAssetHandle removed = registry.registerShader(rhi::shader::ShaderFrequency::Pixel, {}, {}, {});
    EXPECT_TRUE(registry.unregisterShader(removed));
    bridge.pendingEvents.pushBack(
        ShaderReloadEvent{
          removed, {},
           { 5u, 5u }
    }
    );

    EXPECT_EQ(m_host.tickHotReload(1ULL), 0u);
    EXPECT_EQ(registry.getShader(vs), original);
    EXPECT_EQ(registry.getGeneration(vs), 1u);
    EXPECT_EQ(registry.getShaderCount(), 1u);
    m_host.setShaderReloadBridge(nullptr);
}

}   // namespace gp::rdg::tests
