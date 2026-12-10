// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "world/EntityCommandBuffer.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "query/Query.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "world/World.hpp"
#include <gtest/gtest.h>

namespace gp::ecs::tests
{

namespace
{

struct Position
{
    Float32 x{ 0.0f };
};

GP_ECS_COMPONENT(Position);

struct Velocity
{
    Float32 dx{ 0.0f };
};

GP_ECS_COMPONENT(Velocity);

constexpr UInt32 kEntityCount = 4096u;

/// @brief Data shared by every `ParallelFor` batch.
struct RecordContext
{
    const gp::Vector<Entity>* entities{ nullptr };
    EntityCommandBuffer* buffer{ nullptr };
};

/// @brief Per element: even -> destroy; odd -> add Velocity; every fifth -> spawn an entity with Position.
void recordBatch(const UInt32 start, const UInt32 count, void* const rawData, const gp::thread::JobContext&) noexcept
{
    RecordContext& context = *static_cast<RecordContext*>(rawData);
    for (UInt32 i = start; i < start + count; ++i)
    {
        const Entity entity = (*context.entities)[i];
        if (i % 2u == 0u)
        {
            context.buffer->destroy(i, entity);
        }
        else
        {
            context.buffer->add(i, entity, Velocity{ static_cast<Float32>(i) });
        }

        if (i % 5u == 0u)
        {
            const Entity spawned = context.buffer->create(i);
            context.buffer->add(i, spawned, Position{ static_cast<Float32>(i) });
        }
    }
}

/// @brief Fills a world, records the commands from jobs, plays them back, and returns the spawned positions in
///        storage order.
gp::Vector<Float32> runScenario(gp::thread::JobSystem& jobSystem)
{
    World world;
    gp::Vector<Entity> entities;
    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        const Entity entity = world.create();
        world.add(entity, Velocity{ -1.0f });
        entities.pushBack(entity);
    }

    EntityCommandBuffer buffer;
    RecordContext context{ &entities, &buffer };
    EXPECT_EQ(jobSystem.parallelFor(kEntityCount, 64u, &recordBatch, &context), gp::thread::JobSystemResult::Success);
    EXPECT_EQ(buffer.getCommandCount(), kEntityCount + 2u * (kEntityCount / 5u + 1u));

    world.playback(buffer);
    EXPECT_EQ(buffer.getCommandCount(), 0u);

    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        if (i % 2u == 0u)
        {
            EXPECT_FALSE(world.isAlive(entities[i]));
        }
        else
        {
            EXPECT_FLOAT_EQ(world.get<Velocity>(entities[i])->dx, static_cast<Float32>(i));
        }
    }

    gp::Vector<Float32> spawned;
    Query query = world.query<With<Position>>();
    query.forEachChunk(
        [&spawned](ChunkView& chunk) -> void
    {
        for (const Position& position: chunk.read<Position>())
        {
            spawned.pushBack(position.x);
        }
    }
    );
    return spawned;
}

}   // namespace

TEST(EntityCommandBufferTest, RecordingFromParallelForJobsIsDeterministic)
{
    gp::thread::JobSystem jobSystem{};
    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 4u;
    desc.standardFiberCount = 32u;
    desc.largeFiberCount = 8u;
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);

    const gp::Vector<Float32> first = runScenario(jobSystem);
    const gp::Vector<Float32> second = runScenario(jobSystem);

    // Spawns are applied in sort-key order, whichever worker recorded them.
    ASSERT_EQ(first.size(), kEntityCount / 5u + 1u);
    for (UInt32 i = 0u; i < first.size(); ++i)
    {
        EXPECT_FLOAT_EQ(first[i], static_cast<Float32>(i * 5u));
    }
    EXPECT_EQ(first, second);

    jobSystem.shutdown();
}

TEST(EntityCommandBufferTest, PlaceholdersResolveAndDeadTargetsAreDropped)
{
    World world;
    const Entity doomed = world.create();
    EntityCommandBuffer buffer;

    const Entity placeholder = buffer.create(0u);
    EXPECT_FALSE(world.isAlive(placeholder));
    buffer.add(1u, placeholder, Position{ 3.0f });
    buffer.add(1u, placeholder, Velocity{ 4.0f });
    buffer.remove<Velocity>(2u, placeholder);
    buffer.destroy(0u, doomed);
    buffer.add(3u, doomed, Position{ 9.0f });   // Dead at playback: dropped.

    world.playback(buffer);

    EXPECT_FALSE(world.isAlive(doomed));
    EXPECT_EQ(world.getEntityCount(), 1u);
    Query query = world.query<With<Position>, Without<Velocity>>();
    EXPECT_EQ(query.getEntityCount(), 1u);
    query.forEachChunk(
        [](ChunkView& chunk) -> void
    {
        EXPECT_FLOAT_EQ(chunk.read<Position>()[0].x, 3.0f);
    }
    );
}

TEST(EntityCommandBufferTest, ClearDropsRecordedCommandsAndResetsPlaceholders)
{
    World world;
    const Entity target = world.create();
    EntityCommandBuffer buffer;

    const Entity first = buffer.create(0u);
    buffer.add(0u, target, Position{ 1.0f });
    EXPECT_EQ(buffer.getCommandCount(), 2u);

    buffer.clear();
    EXPECT_EQ(buffer.getCommandCount(), 0u);
    EXPECT_EQ(buffer.create(0u), first) << "Placeholder numbering restarts after clear.";

    buffer.clear();
    world.playback(buffer);
    EXPECT_EQ(world.getEntityCount(), 1u);
    EXPECT_FALSE(world.has<Position>(target));
}

TEST(EntityCommandBufferTest, CommandSortedBeforeItsCreateIsDropped)
{
    World world;
    EntityCommandBuffer buffer;

    const Entity placeholder = buffer.create(5u);
    buffer.add(4u, placeholder, Position{ 1.0f });   // Plays before the create: target unresolved.
    buffer.add(5u, placeholder, Velocity{ 2.0f });   // Same key, recorded after: resolved.

    world.playback(buffer);

    Query withPosition = world.query<With<Position>>();
    Query withVelocity = world.query<With<Velocity>>();
    EXPECT_EQ(world.getEntityCount(), 1u);
    EXPECT_EQ(withPosition.getEntityCount(), 0u);
    EXPECT_EQ(withVelocity.getEntityCount(), 1u);
}

}   // namespace gp::ecs::tests
