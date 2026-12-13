// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/extensions/SceneExtensionRegistry.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "builder/RDGBuilder.hpp"
#include "containers/arrays/Vector.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/extensions/SceneExtension.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Hook a `RecordingExtension` saw.
enum class Hook : UInt32
{
    SceneUpdate = 0,
    PreRender = 1,
    PostRender = 2,
    Release = 3
};

/// @brief One call seen by a `RecordingExtension`.
struct HookCall
{
    UInt32 extensionId{ 0u };
    Hook hook{ Hook::SceneUpdate };
    UInt32 viewCount{ 0u };
    const RenderScene* scene{ nullptr };
    const GpuScene* gpuScene{ nullptr };
};

/// @brief Extension appending every hook call to a shared log, so tests can check fan-out and order.
class RecordingExtension final : public ISceneExtension
{
public:
    RecordingExtension(const UInt32 id, gp::Vector<HookCall>& log) noexcept
        : m_id(id)
        , m_log(&log)
    {}

    virtual void onSceneUpdate(
        const RenderScene& scene, [[maybe_unused]] const GpuResourceManager& resources, const GpuScene& gpuScene
    ) noexcept override
    {
        m_log->pushBack(HookCall{ m_id, Hook::SceneUpdate, 0u, &scene, &gpuScene });
    }

    virtual void preRender(
        [[maybe_unused]] gp::rdg::RDGBuilder& builder, const gp::ConstVectorView<RenderView> views
    ) noexcept override
    {
        m_log->pushBack(HookCall{ m_id, Hook::PreRender, static_cast<UInt32>(views.size()) });
    }

    virtual void postRender([[maybe_unused]] gp::rdg::RDGBuilder& builder) noexcept override
    {
        m_log->pushBack(HookCall{ m_id, Hook::PostRender });
    }

    virtual void release() noexcept override
    {
        m_log->pushBack(HookCall{ m_id, Hook::Release });
    }

private:
    UInt32 m_id{ 0u };
    gp::Vector<HookCall>* m_log{ nullptr };
};

/// @brief Extension overriding nothing: every hook is the interface's empty default.
class DefaultExtension final : public ISceneExtension
{};

/// @brief Null RHI, an open headless graph and an empty scene, enough to call every hook.
class SceneExtensionRegistryTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_resources = gp::makeUnique<GpuResourceManager>();
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        m_resources.reset();
    }

    /// @brief Calls every frame hook once, then `release()`.
    /// @param[in,out] registry Registry under test.
    void runFrame(SceneExtensionRegistry& registry) noexcept
    {
        const RenderView views[2]{};
        registry.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
        registry.preRender(m_builder, gp::ConstVectorView<RenderView>(views, 2u));
        registry.postRender(m_builder);
        registry.release();
    }

    ValidationRHIScope m_rhi{};
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "SceneExtensionRegistryTest" };
    gp::rdg::RDGBuilder m_builder;
    gp::UniquePtr<GpuResourceManager> m_resources{};
    RenderScene m_scene{};
    GpuScene m_gpuScene{};
    gp::Vector<HookCall> m_log{};
};

}   // namespace

TEST_F(SceneExtensionRegistryTest, StartsEmptyAndDrivesNothing)
{
    SceneExtensionRegistry registry{};
    EXPECT_EQ(registry.getCount(), 0u);

    runFrame(registry);
    EXPECT_TRUE(m_log.isEmpty());
}

TEST_F(SceneExtensionRegistryTest, RegistersEachExtensionOnce)
{
    SceneExtensionRegistry registry{};
    RecordingExtension first(1u, m_log);
    RecordingExtension second(2u, m_log);

    EXPECT_TRUE(registry.registerExtension(first));
    EXPECT_TRUE(registry.registerExtension(second));
    EXPECT_FALSE(registry.registerExtension(first));
    EXPECT_EQ(registry.getCount(), 2u);
    EXPECT_TRUE(registry.contains(first));
    EXPECT_TRUE(registry.contains(second));
}

TEST_F(SceneExtensionRegistryTest, ContainsOnlyRegisteredExtensions)
{
    SceneExtensionRegistry registry{};
    RecordingExtension registered(1u, m_log);
    RecordingExtension stranger(2u, m_log);
    ASSERT_TRUE(registry.registerExtension(registered));

    EXPECT_TRUE(registry.contains(registered));
    EXPECT_FALSE(registry.contains(stranger));
}

TEST_F(SceneExtensionRegistryTest, FansOutEveryHookInRegistrationOrder)
{
    SceneExtensionRegistry registry{};
    RecordingExtension first(1u, m_log);
    RecordingExtension second(2u, m_log);
    ASSERT_TRUE(registry.registerExtension(first));
    ASSERT_TRUE(registry.registerExtension(second));

    runFrame(registry);

    constexpr Hook kExpectedHooks[] = { Hook::SceneUpdate, Hook::SceneUpdate, Hook::PreRender, Hook::PreRender,
                                        Hook::PostRender,  Hook::PostRender,  Hook::Release,   Hook::Release };
    ASSERT_EQ(m_log.size(), 8u);
    for (UInt32 i = 0u; i < 8u; ++i)
    {
        EXPECT_EQ(m_log[i].hook, kExpectedHooks[i]) << "call " << i;
        EXPECT_EQ(m_log[i].extensionId, (i % 2u) + 1u) << "call " << i;
    }
    EXPECT_EQ(m_log[0].scene, &m_scene);
    EXPECT_EQ(m_log[0].gpuScene, &m_gpuScene);
    EXPECT_EQ(m_log[2].viewCount, 2u);
}

TEST_F(SceneExtensionRegistryTest, UnregisterKeepsTheOthersInOrderWithoutReleasing)
{
    SceneExtensionRegistry registry{};
    RecordingExtension first(1u, m_log);
    RecordingExtension second(2u, m_log);
    RecordingExtension third(3u, m_log);
    ASSERT_TRUE(registry.registerExtension(first));
    ASSERT_TRUE(registry.registerExtension(second));
    ASSERT_TRUE(registry.registerExtension(third));

    EXPECT_TRUE(registry.unregisterExtension(second));
    EXPECT_FALSE(registry.unregisterExtension(second));
    EXPECT_EQ(registry.getCount(), 2u);
    EXPECT_FALSE(registry.contains(second));
    EXPECT_TRUE(m_log.isEmpty());   // The owner decides when `second` releases.

    registry.postRender(m_builder);
    ASSERT_EQ(m_log.size(), 2u);
    EXPECT_EQ(m_log[0].extensionId, 1u);
    EXPECT_EQ(m_log[1].extensionId, 3u);
}

TEST_F(SceneExtensionRegistryTest, DefaultHooksAreNoOps)
{
    SceneExtensionRegistry registry{};
    DefaultExtension extension{};
    ASSERT_TRUE(registry.registerExtension(extension));

    runFrame(registry);
    EXPECT_EQ(registry.getCount(), 1u);
}

}   // namespace gp::renderer::tests
