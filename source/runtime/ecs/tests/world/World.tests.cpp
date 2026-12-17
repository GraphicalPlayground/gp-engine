// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "world/World.hpp"
#include "containers/arrays/Vector.hpp"
#include <gtest/gtest.h>

namespace gp::ecs::tests
{

namespace
{

struct Position
{
    Float32 x{ 0.0f };
    Float32 y{ 0.0f };
    Float32 z{ 0.0f };
};

GP_ECS_COMPONENT(Position);

struct Velocity
{
    Float32 dx{ 0.0f };
    Float32 dy{ 0.0f };
};

GP_ECS_COMPONENT(Velocity);

struct Health
{
    Int32 value{ 0 };
};

GP_ECS_COMPONENT(Health);

/// @brief Reads the change version of `T`'s column in the chunk holding `entity`.
template <typename T>
ChangeVersion columnVersionOf(const World& world, const Entity entity)
{
    const ComponentId id = world.getComponents().find<T>();
    for (const gp::UniquePtr<Archetype>& archetype: world.getArchetypes())
    {
        const UInt32 column = archetype->findColumn(id);
        if (column == Archetype::kInvalidColumn)
        {
            continue;
        }
        for (const Chunk* const chunk: archetype->getChunks())
        {
            for (UInt32 row = 0u; row < chunk->count; ++row)
            {
                if (archetype->getEntities(*chunk)[row] == entity)
                {
                    return chunk->columnVersions[column];
                }
            }
        }
    }
    return 0u;
}

}   // namespace

TEST(WorldTest, CreatedEntityIsAliveWithNoComponents)
{
    World world;
    const Entity entity = world.create();

    EXPECT_TRUE(world.isAlive(entity));
    EXPECT_EQ(world.getEntityCount(), 1u);
    EXPECT_FALSE(world.has<Position>(entity));
    EXPECT_EQ(world.get<Position>(entity), nullptr);
}

TEST(WorldTest, StaleHandleIsRejectedEverywhere)
{
    World world;
    const Entity stale = world.create();
    ASSERT_TRUE(world.add(stale, Position{ 1.0f, 2.0f, 3.0f }));
    ASSERT_TRUE(world.destroy(stale));

    const Entity reused = world.create();   // Takes the freed slot with a new generation.
    ASSERT_TRUE(world.add(reused, Position{ 7.0f, 8.0f, 9.0f }));
    EXPECT_EQ(reused.index, stale.index);
    EXPECT_NE(reused.generation, stale.generation);

    EXPECT_FALSE(world.isAlive(stale));
    EXPECT_EQ(world.get<Position>(stale), nullptr);
    EXPECT_EQ(world.getMutable<Position>(stale), nullptr);
    EXPECT_FALSE(world.has<Position>(stale));
    EXPECT_FALSE(world.add(stale, Velocity{}));
    EXPECT_FALSE(world.remove<Position>(stale));
    EXPECT_FALSE(world.destroy(stale));

    const Position* const position = world.get<Position>(reused);
    ASSERT_NE(position, nullptr);
    EXPECT_FLOAT_EQ(position->x, 7.0f);
    EXPECT_EQ(world.getEntityCount(), 1u);
}

TEST(WorldTest, MoveBetweenArchetypesPreservesValues)
{
    World world;
    const Entity entity = world.create();
    ASSERT_TRUE(world.add(entity, Position{ 1.0f, 2.0f, 3.0f }));
    ASSERT_TRUE(world.add(entity, Health{ 42 }));

    ASSERT_TRUE(world.add(entity, Velocity{ 4.0f, 5.0f }));
    ASSERT_NE(world.get<Position>(entity), nullptr);
    EXPECT_FLOAT_EQ(world.get<Position>(entity)->z, 3.0f);
    EXPECT_EQ(world.get<Health>(entity)->value, 42);
    EXPECT_FLOAT_EQ(world.get<Velocity>(entity)->dy, 5.0f);

    ASSERT_TRUE(world.remove<Position>(entity));
    EXPECT_FALSE(world.has<Position>(entity));
    EXPECT_EQ(world.get<Health>(entity)->value, 42);
    EXPECT_FLOAT_EQ(world.get<Velocity>(entity)->dx, 4.0f);

    EXPECT_FALSE(world.remove<Position>(entity)) << "Removing an absent component fails.";
}

TEST(WorldTest, MovesKeepEveryOtherEntityConsistent)
{
    constexpr UInt32 kEntityCount = 2000u;   // Several chunks per archetype.

    World world;
    gp::Vector<Entity> entities;
    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        const Entity entity = world.create();
        ASSERT_TRUE(world.add(entity, Position{ static_cast<Float32>(i), 0.0f, 0.0f }));
        entities.pushBack(entity);
    }

    // Every third entity moves out (swap-back in the source), every seventh is destroyed.
    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        if (i % 7u == 0u)
        {
            ASSERT_TRUE(world.destroy(entities[i]));
        }
        else if (i % 3u == 0u)
        {
            ASSERT_TRUE(world.add(entities[i], Velocity{ static_cast<Float32>(i), 0.0f }));
        }
    }

    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        if (i % 7u == 0u)
        {
            EXPECT_FALSE(world.isAlive(entities[i]));
            continue;
        }
        const Position* const position = world.get<Position>(entities[i]);
        ASSERT_NE(position, nullptr);
        EXPECT_FLOAT_EQ(position->x, static_cast<Float32>(i));
        EXPECT_EQ(world.has<Velocity>(entities[i]), i % 3u == 0u);
    }
}

TEST(WorldTest, TransitionsReuseCachedArchetypes)
{
    World world;
    const Entity first = world.create();
    ASSERT_TRUE(world.add(first, Position{}));
    ASSERT_TRUE(world.add(first, Velocity{}));
    const USize archetypeCount = world.getArchetypes().size();   // {}, {P}, {P, V}
    EXPECT_EQ(archetypeCount, 3u);

    const Entity second = world.create();
    ASSERT_TRUE(world.add(second, Position{}));
    ASSERT_TRUE(world.add(second, Velocity{}));
    ASSERT_TRUE(world.remove<Velocity>(second));
    EXPECT_EQ(world.getArchetypes().size(), archetypeCount);

    // Reaching {P, V} through another order lands on the same archetype through the signature map.
    const Entity third = world.create();
    ASSERT_TRUE(world.add(third, Velocity{}));
    ASSERT_TRUE(world.add(third, Position{}));
    EXPECT_EQ(world.getArchetypes().size(), archetypeCount + 1u);   // Only {V} is new.

    const Archetype& empty = *world.getArchetypes()[0];
    const ComponentId position = world.getComponents().find<Position>();
    ArchetypeEdge& edge = const_cast<Archetype&>(empty).getEdge(position);
    ASSERT_NE(edge.add, nullptr);
    EXPECT_EQ(edge.add->getEdge(position).remove, &empty);
}

TEST(WorldTest, AddingAnExistingComponentOverwritesInPlace)
{
    World world;
    const Entity entity = world.create();
    ASSERT_TRUE(world.add(entity, Health{ 1 }));
    const USize archetypeCount = world.getArchetypes().size();

    ASSERT_TRUE(world.add(entity, Health{ 2 }));

    EXPECT_EQ(world.get<Health>(entity)->value, 2);
    EXPECT_EQ(world.getArchetypes().size(), archetypeCount);
}

TEST(WorldTest, OnlyMutableAccessStampsTheColumnVersion)
{
    World world;
    const Entity entity = world.create();
    ASSERT_TRUE(world.add(entity, Health{ 1 }));
    const ChangeVersion added = world.getVersion();
    EXPECT_EQ(columnVersionOf<Health>(world, entity), added);

    world.incrementVersion();
    (void)world.get<Health>(entity);
    EXPECT_EQ(columnVersionOf<Health>(world, entity), added) << "Reads must not dirty the column.";

    Health* const health = world.getMutable<Health>(entity);
    ASSERT_NE(health, nullptr);
    health->value = 5;
    EXPECT_EQ(columnVersionOf<Health>(world, entity), added + 1u);
    EXPECT_EQ(world.get<Health>(entity)->value, 5);
}

TEST(WorldRemovalLogTest, RemoveAndDestroyAreLoggedInOrder)
{
    World world;
    world.trackRemovals<Health>();
    const Entity removed = world.create();
    const Entity destroyed = world.create();
    const Entity kept = world.create();
    world.add(removed, Health{ 1 });
    world.add(destroyed, Health{ 2 });
    world.add(kept, Health{ 3 });

    EXPECT_TRUE(world.remove<Health>(removed));
    EXPECT_TRUE(world.destroy(destroyed));

    gp::Vector<Entity> log;
    world.consumeRemovals<Health>(log);
    ASSERT_EQ(log.size(), 2u);
    EXPECT_EQ(log[0].index, removed.index);
    EXPECT_EQ(log[0].generation, removed.generation);
    EXPECT_EQ(log[1].index, destroyed.index);
    EXPECT_TRUE(world.isAlive(log[0]));    // Component removed: the entity still resolves.
    EXPECT_FALSE(world.isAlive(log[1]));   // Destroyed: the handle is stale.
}

TEST(WorldRemovalLogTest, ConsumeDrainsTheLog)
{
    World world;
    world.trackRemovals<Health>();
    const Entity entity = world.create();
    world.add(entity, Health{});
    EXPECT_TRUE(world.remove<Health>(entity));

    gp::Vector<Entity> log;
    world.consumeRemovals<Health>(log);
    EXPECT_EQ(log.size(), 1u);
    world.consumeRemovals<Health>(log);
    EXPECT_TRUE(log.isEmpty());
}

TEST(WorldRemovalLogTest, OnlyTrackedComponentsAreLogged)
{
    World world;
    world.trackRemovals<Health>();
    world.trackRemovals<Health>();   // Idempotent.
    const Entity entity = world.create();
    world.add(entity, Position{});
    world.add(entity, Velocity{});
    EXPECT_TRUE(world.remove<Velocity>(entity));
    EXPECT_TRUE(world.destroy(entity));   // Had Position only: nothing tracked.

    gp::Vector<Entity> log;
    world.consumeRemovals<Health>(log);
    EXPECT_TRUE(log.isEmpty());
    world.consumeRemovals<Velocity>(log);   // Never tracked.
    EXPECT_TRUE(log.isEmpty());
}

TEST(WorldRemovalLogTest, FailedRemovalAndOtherStructuralChangesAreNotLogged)
{
    World world;
    world.trackRemovals<Health>();
    const Entity entity = world.create();
    EXPECT_FALSE(world.remove<Health>(entity));   // Never had it.
    world.add(entity, Health{});
    world.add(entity, Position{});                // Archetype move, Health kept.
    EXPECT_FALSE(world.destroy(Entity{}));        // Invalid handle.

    gp::Vector<Entity> log;
    world.consumeRemovals<Health>(log);
    EXPECT_TRUE(log.isEmpty());
}

TEST(WorldRemovalLogTest, CommandBufferPlaybackIsLogged)
{
    World world;
    world.trackRemovals<Health>();
    const Entity removed = world.create();
    const Entity destroyed = world.create();
    world.add(removed, Health{});
    world.add(destroyed, Health{});

    EntityCommandBuffer commands;
    commands.remove<Health>(0u, removed);
    commands.destroy(1u, destroyed);
    world.playback(commands);

    gp::Vector<Entity> log;
    world.consumeRemovals<Health>(log);
    EXPECT_EQ(log.size(), 2u);
}

}   // namespace gp::ecs::tests
