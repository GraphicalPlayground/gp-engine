// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/systems/TransformSystem.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "scene/components/NameComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "world/World.hpp"
#include <gtest/gtest.h>

namespace gp::engine::tests
{

namespace
{

/// @brief Local transform translated by `(x, y, z)` with uniform `scale` and no rotation.
LocalTransform makeLocal(const Float32 x, const Float32 y, const Float32 z, const Float32 scale = 1.0f)
{
    const simd::QuatF rotation = simd::quatIdentity();
    return LocalTransform{
        simd::vqvSet(rotation, simd::vectorSet(x, y, z, 0.0f), simd::vectorSet(scale, scale, scale, 0.0f))
    };
}

/// @brief Creates an entity with a local transform, an identity world transform and an optional parent.
ecs::Entity spawn(ecs::World& world, const LocalTransform& local, const ecs::Entity parent = ecs::Entity::invalid())
{
    const ecs::Entity entity = world.create();
    world.add(entity, local);
    world.add(entity, WorldTransform{});
    if (parent.isValid())
    {
        world.add(entity, Parent{ parent });
    }
    return entity;
}

/// @brief World-space translation of an entity.
math::Vector3<Float32> getWorldPosition(const ecs::World& world, const ecs::Entity entity)
{
    const WorldTransform* const transform = world.get<WorldTransform>(entity);
    EXPECT_NE(transform, nullptr);
    const math::Matrix3x4F& m = transform->worldFromLocal;
    return math::Vector3<Float32>{ m.m03, m.m13, m.m23 };
}

}   // namespace

TEST(TransformSystemTest, ThreeLevelHierarchyComposesParentFirst)
{
    ecs::World world;
    TransformSystem system(world);
    const ecs::Entity root = spawn(world, makeLocal(1.0f, 0.0f, 0.0f, 2.0f));
    // Created out of order: only the depth sort puts the child before the grandchild.
    const ecs::Entity grandchild = world.create();
    const ecs::Entity child = spawn(world, makeLocal(2.0f, 0.0f, 0.0f), root);
    world.add(grandchild, makeLocal(3.0f, 0.0f, 0.0f));
    world.add(grandchild, WorldTransform{});
    world.add(grandchild, Parent{ child });

    system.update();

    EXPECT_FLOAT_EQ(getWorldPosition(world, root).x, 1.0f);
    EXPECT_FLOAT_EQ(getWorldPosition(world, child).x, 5.0f);         // 1 + 2 * 2
    EXPECT_FLOAT_EQ(getWorldPosition(world, grandchild).x, 11.0f);   // 5 + 2 * 3

    // Moving the root alone moves the whole chain.
    world.incrementVersion();
    *world.getMutable<LocalTransform>(root) = makeLocal(0.0f, 4.0f, 0.0f, 2.0f);
    system.update();
    EXPECT_FLOAT_EQ(getWorldPosition(world, grandchild).x, 10.0f);
    EXPECT_FLOAT_EQ(getWorldPosition(world, grandchild).y, 4.0f);
}

TEST(TransformSystemTest, ReparentRecomputesTheChild)
{
    ecs::World world;
    TransformSystem system(world);
    const ecs::Entity first = spawn(world, makeLocal(10.0f, 0.0f, 0.0f));
    const ecs::Entity second = spawn(world, makeLocal(-10.0f, 0.0f, 0.0f));
    const ecs::Entity child = spawn(world, makeLocal(1.0f, 0.0f, 0.0f), first);
    system.update();
    EXPECT_FLOAT_EQ(getWorldPosition(world, child).x, 11.0f);

    // Neither the child's local nor its new parent moves: only the `Parent` change can trigger the update.
    world.incrementVersion();
    world.getMutable<Parent>(child)->entity = second;
    system.update();
    EXPECT_FLOAT_EQ(getWorldPosition(world, child).x, -9.0f);

    // Removing the parent makes it a root.
    world.incrementVersion();
    world.remove<Parent>(child);
    system.update();
    EXPECT_FLOAT_EQ(getWorldPosition(world, child).x, 1.0f);
}

TEST(TransformSystemTest, VersionBumpsOnlyInTouchedChunks)
{
    ecs::World world;
    TransformSystem system(world);
    const ecs::Entity moved = spawn(world, makeLocal(0.0f, 0.0f, 0.0f));
    const ecs::Entity still = spawn(world, makeLocal(5.0f, 0.0f, 0.0f));
    world.add(still, NameComponent{});   // Different archetype, so a different chunk.
    system.update();

    ecs::Query query = world.query<ecs::With<const WorldTransform>>();
    const auto readVersions = [&query](ecs::ChangeVersion& outMoved, ecs::ChangeVersion& outStill) -> void
    {
        query.forEachChunk(
            [&outMoved, &outStill](ecs::ChunkView& chunk) -> void
        {
            ecs::ChangeVersion& target = chunk.has<NameComponent>() ? outStill : outMoved;
            target = chunk.getColumnVersion<WorldTransform>();
        }
        );
    };
    ecs::ChangeVersion movedBefore = 0u;
    ecs::ChangeVersion stillBefore = 0u;
    readVersions(movedBefore, stillBefore);

    world.incrementVersion();
    world.getMutable<LocalTransform>(moved)->transform.translation = simd::vectorSet(3.0f, 0.0f, 0.0f, 0.0f);
    system.update();

    ecs::ChangeVersion movedAfter = 0u;
    ecs::ChangeVersion stillAfter = 0u;
    readVersions(movedAfter, stillAfter);
    EXPECT_TRUE(ecs::isVersionNewer(movedAfter, movedBefore));
    EXPECT_EQ(stillAfter, stillBefore);
    EXPECT_FLOAT_EQ(getWorldPosition(world, moved).x, 3.0f);
    EXPECT_FLOAT_EQ(getWorldPosition(world, still).x, 5.0f);
}

}   // namespace gp::engine::tests
