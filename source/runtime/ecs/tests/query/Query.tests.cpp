// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "query/Query.hpp"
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

struct Frozen
{
    UInt8 unused{ 0u };
};

GP_ECS_COMPONENT(Frozen);

Entity spawn(World& world, const Float32 x, const bool hasVelocity, const bool isFrozen)
{
    const Entity entity = world.create();
    world.add(entity, Position{ x });
    if (hasVelocity)
    {
        world.add(entity, Velocity{ 1.0f });
    }
    if (isFrozen)
    {
        world.add(entity, Frozen{});
    }
    return entity;
}

}   // namespace

TEST(QueryTest, WithAndWithoutSelectMatchingArchetypes)
{
    World world;
    spawn(world, 1.0f, false, false);   // {P}
    spawn(world, 2.0f, true, false);    // {P, V}
    spawn(world, 3.0f, true, true);     // {P, V, F}
    spawn(world, 4.0f, false, true);    // {P, F}

    Query moving = world.query<With<const Position, Velocity>, Without<Frozen>>();
    EXPECT_EQ(moving.getArchetypeCount(), 1u);
    EXPECT_EQ(moving.getEntityCount(), 1u);

    Query positioned = world.query<With<Position>>();
    EXPECT_EQ(positioned.getEntityCount(), 4u);

    Query notFrozen = world.query<Without<Frozen>>();   // Includes the empty archetype.
    EXPECT_EQ(notFrozen.getEntityCount(), 2u);
}

TEST(QueryTest, ChunkViewsAlignEntitiesAndColumns)
{
    World world;
    for (UInt32 i = 0u; i < 1500u; ++i)   // Spans several chunks.
    {
        spawn(world, static_cast<Float32>(i), true, false);
    }

    Query query = world.query<With<Position, Velocity>>();
    UInt32 visited = 0u;
    UInt32 chunkCount = 0u;
    query.forEachChunk(
        [&world, &visited, &chunkCount](ChunkView& chunk) -> void
    {
        ++chunkCount;
        const gp::ConstVectorView<Entity> entities = chunk.getEntities();
        const gp::ConstVectorView<Position> positions = chunk.read<Position>();
        gp::VectorView<Velocity> velocities = chunk.write<Velocity>();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            EXPECT_FLOAT_EQ(positions[row].x, world.get<Position>(entities[row])->x);
            velocities[row].dx = positions[row].x * 2.0f;
            ++visited;
        }
    }
    );

    EXPECT_EQ(visited, 1500u);
    EXPECT_GT(chunkCount, 1u);
    const Entity probe = world.getArchetypes().back()->getEntities(*world.getArchetypes().back()->getChunks()[0])[7];
    EXPECT_FLOAT_EQ(world.get<Velocity>(probe)->dx, world.get<Position>(probe)->x * 2.0f);
}

TEST(QueryTest, CachedMatchesPickUpArchetypesCreatedLater)
{
    World world;
    Query query = world.query<With<Position>>();
    EXPECT_EQ(query.getArchetypeCount(), 0u);

    spawn(world, 1.0f, false, false);
    EXPECT_EQ(query.getArchetypeCount(), 1u);

    spawn(world, 2.0f, true, false);
    EXPECT_EQ(query.getArchetypeCount(), 2u);
    EXPECT_EQ(query.getEntityCount(), 2u);

    EXPECT_EQ(query.getArchetypeCount(), 2u) << "A stable world must not add duplicate matches.";
}

}   // namespace gp::ecs::tests
