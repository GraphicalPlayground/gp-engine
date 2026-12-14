// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/systems/RenderSyncSystem.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/RenderScene.hpp"
#include "scene/systems/TransformSystem.hpp"
#include "world/World.hpp"
#include <gtest/gtest.h>

namespace gp::engine::tests
{

namespace
{

/// @brief A world, its render mirror, and the two systems between them; no GPU involved.
class RenderSyncSystemTest : public ::testing::Test
{
protected:
    /// @brief Runs one frame of the systems, in `Scene::update()` order.
    void tick()
    {
        m_transforms.update();
        m_renderSync.update();
        m_world.incrementVersion();
    }

    /// @brief Spawns a mesh entity at `x`.
    ecs::Entity spawnMesh(const Float32 x)
    {
        const ecs::Entity entity = m_world.create();
        LocalTransform local{};
        local.transform.translation = simd::vectorSet(x, 0.0f, 0.0f, 0.0f);
        m_world.add(entity, local);
        m_world.add(entity, WorldTransform{});
        m_world.add(entity, StaticMeshComponent{});
        return entity;
    }

    /// @brief Counts the dirty instances of the render scene.
    UInt32 countDirtyInstances() const
    {
        gp::Vector<renderer::RenderSceneRange> ranges;
        m_renderScene.collectDirtyRanges(ranges);
        UInt32 count = 0u;
        for (const renderer::RenderSceneRange& range: ranges)
        {
            count += range.count;
        }
        return count;
    }

    ecs::World m_world{};
    renderer::RenderScene m_renderScene{};
    TransformSystem m_transforms{ m_world };
    RenderSyncSystem m_renderSync{ m_world, m_renderScene };
};

}   // namespace

TEST_F(RenderSyncSystemTest, MovedEntityUpdatesExactlyOneInstance)
{
    const ecs::Entity moved = spawnMesh(0.0f);
    static_cast<void>(spawnMesh(1.0f));   // Same archetype, same chunk as `moved`.
    tick();
    ASSERT_EQ(m_renderScene.getInstanceCount(), 2u);
    const RenderInstanceLink* const link = m_world.get<RenderInstanceLink>(moved);
    ASSERT_NE(link, nullptr);
    m_renderScene.clearDirty();

    tick();   // Nothing written: nothing to upload.
    EXPECT_EQ(countDirtyInstances(), 0u);

    m_world.getMutable<LocalTransform>(moved)->transform.translation = simd::vectorSet(7.0f, 0.0f, 0.0f, 0.0f);
    tick();
    EXPECT_EQ(countDirtyInstances(), 1u);
    const UInt32 index = m_renderScene.findInstanceIndex(m_world.get<RenderInstanceLink>(moved)->handle);
    ASSERT_LT(index, m_renderScene.getInstanceCount());
    EXPECT_FLOAT_EQ(m_renderScene.getWorldFromLocal()[index].m03, 7.0f);
}

TEST_F(RenderSyncSystemTest, DestroyedEntityRemovesItsInstance)
{
    const ecs::Entity destroyed = spawnMesh(0.0f);
    const ecs::Entity kept = spawnMesh(1.0f);
    tick();
    ASSERT_EQ(m_renderScene.getInstanceCount(), 2u);
    const renderer::RenderInstanceHandle destroyedHandle = m_world.get<RenderInstanceLink>(destroyed)->handle;

    EXPECT_TRUE(m_world.destroy(destroyed));
    tick();
    EXPECT_EQ(m_renderScene.getInstanceCount(), 1u);
    EXPECT_EQ(m_renderScene.findInstanceIndex(destroyedHandle), kInvalidHandleIndex);
    EXPECT_NE(m_renderScene.findInstanceIndex(m_world.get<RenderInstanceLink>(kept)->handle), kInvalidHandleIndex);
}

TEST_F(RenderSyncSystemTest, LightChangeUpdatesTheRenderLight)
{
    const ecs::Entity entity = m_world.create();
    LocalTransform local{};
    local.transform.translation = simd::vectorSet(0.0f, 2.0f, 0.0f, 0.0f);
    m_world.add(entity, local);
    m_world.add(entity, WorldTransform{});
    LightComponent light{};
    light.intensity = 3.0f;
    m_world.add(entity, light);
    tick();
    ASSERT_EQ(m_renderScene.getLights().size(), 1u);
    EXPECT_FLOAT_EQ(m_renderScene.getLights()[0].position[1], 2.0f);
    EXPECT_FLOAT_EQ(m_renderScene.getLights()[0].color[0], 3.0f);
    m_renderScene.clearDirty();

    tick();
    EXPECT_FALSE(m_renderScene.areLightsDirty());

    m_world.getMutable<LightComponent>(entity)->intensity = 5.0f;
    tick();
    EXPECT_TRUE(m_renderScene.areLightsDirty());
    EXPECT_FLOAT_EQ(m_renderScene.getLights()[0].color[0], 5.0f);

    EXPECT_TRUE(m_world.destroy(entity));
    tick();
    EXPECT_EQ(m_renderScene.getLights().size(), 0u);
}

TEST_F(RenderSyncSystemTest, SpotLightCopiesItsConesToTheRenderLight)
{
    const ecs::Entity entity = m_world.create();
    m_world.add(entity, LocalTransform{});
    m_world.add(entity, WorldTransform{});
    LightComponent light{};
    light.type = renderer::GpuLightType::Spot;
    light.spotCosInner = 0.9f;
    light.spotCosOuter = 0.7f;
    m_world.add(entity, light);
    tick();
    ASSERT_EQ(m_renderScene.getLights().size(), 1u);
    EXPECT_EQ(m_renderScene.getLights()[0].type, renderer::GpuLightType::Spot);
    EXPECT_FLOAT_EQ(m_renderScene.getLights()[0].spotCosInner, 0.9f);
    EXPECT_FLOAT_EQ(m_renderScene.getLights()[0].spotCosOuter, 0.7f);
}

}   // namespace gp::engine::tests
