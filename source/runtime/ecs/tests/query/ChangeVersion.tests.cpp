// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/arrays/Vector.hpp"
#include "query/Query.hpp"
#include "world/World.hpp"
#include <gtest/gtest.h>

namespace gp::ecs::tests
{

namespace
{

struct Transform
{
    Float32 x{ 0.0f };
};

GP_ECS_COMPONENT(Transform);

struct Tint
{
    UInt32 rgba{ 0u };
};

GP_ECS_COMPONENT(Tint);

/// @brief Runs a `Changed<Transform>` pass the way a sync system would and returns the visited chunk count.
UInt32 syncChangedTransforms(Query& query, ChangeVersion& inOutLastSeen, const World& world)
{
    UInt32 visitedChunks = 0u;
    query.forEachChunk(
        inOutLastSeen,
        [&visitedChunks](ChunkView& chunk) -> void
    {
        (void)chunk.read<Transform>();
        ++visitedChunks;
    }
    );
    inOutLastSeen = world.getVersion();
    return visitedChunks;
}

}   // namespace

TEST(ChangeVersionTest, UntouchedChunksAreSkipped)
{
    World world;
    gp::Vector<Entity> entities;
    for (UInt32 i = 0u; i < 3000u; ++i)
    {
        const Entity entity = world.create();
        world.add(entity, Transform{ static_cast<Float32>(i) });
        world.add(entity, Tint{});
        entities.pushBack(entity);
    }

    Query query = world.query<Changed<Transform>>();
    const UInt32 chunkCount = static_cast<UInt32>(world.getArchetypes().back()->getChunks().size());
    ASSERT_GT(chunkCount, 2u);

    ChangeVersion lastSeen = 0u;
    EXPECT_EQ(syncChangedTransforms(query, lastSeen, world), chunkCount) << "First pass sees everything.";

    world.incrementVersion();
    EXPECT_EQ(syncChangedTransforms(query, lastSeen, world), 0u) << "Nothing written since the last pass.";

    world.incrementVersion();
    world.getMutable<Transform>(entities[0])->x = -1.0f;   // Lives in the first chunk.
    EXPECT_EQ(syncChangedTransforms(query, lastSeen, world), 1u);

    world.incrementVersion();
    world.getMutable<Tint>(entities[0])->rgba = 0xFFu;   // Not a watched column.
    (void)world.get<Transform>(entities[1]);             // Reads never dirty.
    EXPECT_EQ(syncChangedTransforms(query, lastSeen, world), 0u);
}

TEST(ChangeVersionTest, ChunkViewWriteMarksOnlyItsColumn)
{
    World world;
    const Entity entity = world.create();
    world.add(entity, Transform{});
    world.add(entity, Tint{});

    Query transforms = world.query<Changed<Transform>>();
    Query tints = world.query<Changed<Tint>>();
    Query writer = world.query<With<Tint>>();

    world.incrementVersion();
    const ChangeVersion lastSeen = world.getVersion() - 1u;
    writer.forEachChunk(
        [](ChunkView& chunk) -> void
    {
        chunk.write<Tint>()[0].rgba = 7u;
    }
    );

    UInt32 tintChunks = 0u;
    tints.forEachChunk(
        lastSeen,
        [&tintChunks](ChunkView&) -> void
    {
        ++tintChunks;
    }
    );
    UInt32 transformChunks = 0u;
    transforms.forEachChunk(
        lastSeen,
        [&transformChunks](ChunkView&) -> void
    {
        ++transformChunks;
    }
    );

    EXPECT_EQ(tintChunks, 1u);
    EXPECT_EQ(transformChunks, 0u);
}

TEST(ChangeVersionTest, ChunkViewReportsPresenceAndColumnVersions)
{
    World world;
    const Entity entity = world.create();
    world.add(entity, Transform{});
    const ChangeVersion created = world.getVersion();

    world.incrementVersion();
    world.getMutable<Transform>(entity)->x = 1.0f;

    Query query = world.query<With<Transform>>();
    UInt32 visited = 0u;
    query.forEachChunk(
        [&visited, &world, created](ChunkView& chunk) -> void
    {
        ++visited;
        EXPECT_TRUE(chunk.has<Transform>());
        EXPECT_FALSE(chunk.has<Tint>());
        EXPECT_EQ(chunk.getColumnVersion<Transform>(), world.getVersion());
        EXPECT_NE(chunk.getColumnVersion<Transform>(), created);
    }
    );
    EXPECT_EQ(visited, 1u);
}

TEST(ChangeVersionTest, PerSystemVersionBumpSeesWritesMadeLaterInTheSameFrame)
{
    World world;
    const Entity entity = world.create();
    world.add(entity, Transform{});
    Query consumer = world.query<Changed<Transform>>();

    // Frame 1: the consumer runs first, then a writer system. Each system update bumps the version.
    world.incrementVersion();
    ChangeVersion lastSeen = 0u;
    EXPECT_EQ(syncChangedTransforms(consumer, lastSeen, world), 1u);
    world.incrementVersion();
    world.getMutable<Transform>(entity)->x = 5.0f;

    // Frame 2: the consumer must see the writer's frame-1 write.
    world.incrementVersion();
    EXPECT_EQ(syncChangedTransforms(consumer, lastSeen, world), 1u);
    world.incrementVersion();
    EXPECT_EQ(syncChangedTransforms(consumer, lastSeen, world), 0u);
}

}   // namespace gp::ecs::tests
