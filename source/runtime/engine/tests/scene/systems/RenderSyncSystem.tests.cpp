// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/systems/RenderSyncSystem.hpp"
#include "platforms/base/system/Time.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/RenderScene.hpp"
#include "scene/systems/TransformSystem.hpp"
#include "threading/jobs/JobSystem.hpp"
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

TEST_F(RenderSyncSystemTest, SkinnedMeshPosesItsBonesInMeshSpaceEveryFrame)
{
    const ecs::Entity mesh = spawnMesh(10.0f);
    const ecs::Entity joint0 = m_world.create();
    const ecs::Entity joint1 = m_world.create();
    for (const ecs::Entity joint: { joint0, joint1 })
    {
        LocalTransform local{};
        local.transform.translation = simd::vectorSet((joint == joint0) ? 12.0f : 13.0f, 0.0f, 0.0f, 0.0f);
        m_world.add(joint, local);
        m_world.add(joint, WorldTransform{});
    }
    SkinJoint joints[2]{};
    joints[0].entity = joint0;
    joints[1].entity = joint1;
    joints[1].inverseBindMatrix = math::Matrix3x4F::translation(math::Vector3<Float32>(-4.0f, 0.0f, 0.0f));
    SkinnedMeshComponent skinned{};
    skinned.jointRunOffset = appendSkinJoints(gp::ConstVectorView<SkinJoint>(joints, 2u));
    skinned.jointCount = 2u;
    m_world.add(mesh, skinned);
    tick();

    ASSERT_EQ(m_renderScene.getInstanceCount(), 1u);
    const renderer::RenderInstanceFlags flags = m_renderScene.getInstanceData()[0].flags;
    EXPECT_NE(flags & renderer::RenderInstanceFlags::Skinned, renderer::RenderInstanceFlags::None);
    EXPECT_NE(flags & renderer::RenderInstanceFlags::Dynamic, renderer::RenderInstanceFlags::None);
    // inverse(meshWorld) * jointWorld * inverseBind: (-10 + 12) and (-10 + 13 - 4).
    gp::ConstVectorView<math::Matrix3x4F> bones = m_renderScene.getInstanceBones(0u);
    ASSERT_EQ(bones.size(), 2u);
    EXPECT_FLOAT_EQ(bones[0].m03, 2.0f);
    EXPECT_FLOAT_EQ(bones[1].m03, -1.0f);

    // A joint moving alone re-poses the mesh; a destroyed joint falls back to the identity.
    m_renderScene.clearDirty();
    m_world.getMutable<LocalTransform>(joint0)->transform.translation = simd::vectorSet(20.0f, 0.0f, 0.0f, 0.0f);
    m_world.destroy(joint1);
    tick();
    EXPECT_EQ(countDirtyInstances(), 1u);
    bones = m_renderScene.getInstanceBones(0u);
    ASSERT_EQ(bones.size(), 2u);
    EXPECT_FLOAT_EQ(bones[0].m03, 10.0f);
    EXPECT_FLOAT_EQ(bones[1].m03, 0.0f);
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

TEST_F(RenderSyncSystemTest, MeshRemovalOnLiveEntityRemovesItsInstanceImmediately)
{
    const ecs::Entity entity = spawnMesh(0.0f);
    tick();
    ASSERT_EQ(m_renderScene.getInstanceCount(), 1u);
    const renderer::RenderInstanceHandle handle = m_world.get<RenderInstanceLink>(entity)->handle;

    EXPECT_TRUE(m_world.remove<StaticMeshComponent>(entity));
    tick();
    EXPECT_TRUE(m_world.isAlive(entity));
    EXPECT_EQ(m_renderScene.getInstanceCount(), 0u);
    EXPECT_EQ(m_renderScene.findInstanceIndex(handle), kInvalidHandleIndex);
    EXPECT_FALSE(m_world.has<RenderInstanceLink>(entity));   // Dropped with the instance.

    // Moving the mesh-less entity must not touch the scene.
    m_world.getMutable<LocalTransform>(entity)->transform.translation = simd::vectorSet(3.0f, 0.0f, 0.0f, 0.0f);
    tick();
    EXPECT_EQ(m_renderScene.getInstanceCount(), 0u);
}

TEST_F(RenderSyncSystemTest, ReaddedMeshIsMirroredAgain)
{
    const ecs::Entity entity = spawnMesh(0.0f);
    tick();
    EXPECT_TRUE(m_world.remove<StaticMeshComponent>(entity));
    tick();
    ASSERT_EQ(m_renderScene.getInstanceCount(), 0u);

    EXPECT_TRUE(m_world.add(entity, StaticMeshComponent{}));
    tick();
    EXPECT_EQ(m_renderScene.getInstanceCount(), 1u);
    const RenderInstanceLink* const link = m_world.get<RenderInstanceLink>(entity);
    ASSERT_NE(link, nullptr);
    EXPECT_NE(m_renderScene.findInstanceIndex(link->handle), kInvalidHandleIndex);
}

TEST_F(RenderSyncSystemTest, LightRemovalOnLiveEntityRemovesTheRenderLight)
{
    const ecs::Entity entity = m_world.create();
    m_world.add(entity, LocalTransform{});
    m_world.add(entity, WorldTransform{});
    m_world.add(entity, LightComponent{});
    tick();
    ASSERT_EQ(m_renderScene.getLights().size(), 1u);

    EXPECT_TRUE(m_world.remove<LightComponent>(entity));
    tick();
    EXPECT_EQ(m_renderScene.getLights().size(), 0u);
    EXPECT_FALSE(m_world.has<RenderLightLink>(entity));
}

TEST_F(RenderSyncSystemTest, SpawnedAndDestroyedBetweenUpdatesIsIgnored)
{
    const ecs::Entity kept = spawnMesh(1.0f);
    tick();
    const ecs::Entity transient = spawnMesh(0.0f);
    EXPECT_TRUE(m_world.destroy(transient));
    tick();
    EXPECT_EQ(m_renderScene.getInstanceCount(), 1u);
    EXPECT_NE(m_renderScene.findInstanceIndex(m_world.get<RenderInstanceLink>(kept)->handle), kInvalidHandleIndex);
}

TEST_F(RenderSyncSystemTest, RecycledEntitySlotDoesNotRemoveTheNewInstance)
{
    const ecs::Entity first = spawnMesh(0.0f);
    tick();
    EXPECT_TRUE(m_world.destroy(first));
    tick();
    const ecs::Entity second = spawnMesh(2.0f);   // Typically reuses `first`'s slot with a new generation.
    tick();
    ASSERT_EQ(m_renderScene.getInstanceCount(), 1u);
    // The stale handle of `first` is logged nowhere now; a second destroy of it must not hit `second`.
    EXPECT_FALSE(m_world.destroy(first));
    tick();
    EXPECT_EQ(m_renderScene.getInstanceCount(), 1u);
    EXPECT_NE(m_renderScene.findInstanceIndex(m_world.get<RenderInstanceLink>(second)->handle), kInvalidHandleIndex);
}

namespace
{

/// @brief `RenderSyncSystemTest` with both systems spread over a four-worker job system.
class ParallelRenderSyncSystemTest : public RenderSyncSystemTest
{
protected:
    virtual void SetUp() override
    {
        gp::thread::JobSystemDesc desc{};
        desc.workerThreadCount = 4u;
        desc.standardFiberCount = 32u;
        desc.largeFiberCount = 4u;
        ASSERT_EQ(m_jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
        m_transforms.setJobSystem(&m_jobSystem);
        m_renderSync.setJobSystem(&m_jobSystem);
    }

    virtual void TearDown() override
    {
        m_transforms.setJobSystem(nullptr);
        m_renderSync.setJobSystem(nullptr);
        m_jobSystem.shutdown();
    }

    gp::thread::JobSystem m_jobSystem{};
};

}   // namespace

TEST_F(ParallelRenderSyncSystemTest, MovedLightsAndMeshesMatchTheSerialResult)
{
    gp::Vector<ecs::Entity> meshes;
    for (UInt32 i = 0u; i < 5000u; ++i)
    {
        meshes.pushBack(spawnMesh(static_cast<Float32>(i)));
    }
    const ecs::Entity light = m_world.create();
    m_world.add(light, LocalTransform{});
    m_world.add(light, WorldTransform{});
    m_world.add(light, LightComponent{});
    tick();
    m_renderScene.clearDirty();

    for (UInt32 i = 0u; i < meshes.size(); ++i)
    {
        m_world.getMutable<LocalTransform>(meshes[i])->transform.translation =
            simd::vectorSet(static_cast<Float32>(i), 5.0f, 0.0f, 0.0f);
    }
    m_world.getMutable<LightComponent>(light)->intensity = 4.0f;
    tick();

    EXPECT_EQ(countDirtyInstances(), 5000u);
    for (UInt32 i = 0u; i < meshes.size(); ++i)
    {
        const UInt32 index = m_renderScene.findInstanceIndex(m_world.get<RenderInstanceLink>(meshes[i])->handle);
        ASSERT_LT(index, m_renderScene.getInstanceCount());
        EXPECT_FLOAT_EQ(m_renderScene.getWorldFromLocal()[index].m03, static_cast<Float32>(i));
        EXPECT_FLOAT_EQ(m_renderScene.getWorldFromLocal()[index].m13, 5.0f);
    }
    EXPECT_FLOAT_EQ(m_renderScene.getLights()[0].color[0], 4.0f);
}

TEST_F(ParallelRenderSyncSystemTest, HundredThousandEntitiesExtractUnderTheFrameBudget)
{
    constexpr UInt32 kEntityCount = 100000u;
    constexpr UInt64 kFrameBudgetNanoseconds = 16666667u;   // 60 Hz.
    gp::Vector<ecs::Entity> meshes;
    meshes.reserve(kEntityCount);
    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        meshes.pushBack(spawnMesh(static_cast<Float32>(i)));
    }
    tick();
    ASSERT_EQ(m_renderScene.getInstanceCount(), kEntityCount);
    m_renderScene.clearDirty();

    // Gameplay moves every entity; the measured part is the transform + extraction frame.
    for (const ecs::Entity entity: meshes)
    {
        m_world.getMutable<LocalTransform>(entity)->transform.translation = simd::vectorSet(1.0f, 2.0f, 3.0f, 0.0f);
    }
    const UInt64 start = gp::platform::Time::nowNanoseconds();
    tick();
    const UInt64 elapsed = gp::platform::Time::nowNanoseconds() - start;

    EXPECT_EQ(countDirtyInstances(), kEntityCount);
    EXPECT_LT(elapsed, kFrameBudgetNanoseconds) << "100k-entity transform + extraction took " << elapsed << " ns";
}

}   // namespace gp::engine::tests
