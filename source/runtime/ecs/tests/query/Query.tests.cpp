// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "query/Query.hpp"
#include "threading/atomics/Atomic.hpp"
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

namespace
{

/// @brief A running job system with four background workers, shut down on destruction.
class ParallelQueryTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        gp::thread::JobSystemDesc desc{};
        desc.workerThreadCount = 4u;
        desc.standardFiberCount = 32u;
        desc.largeFiberCount = 4u;
        ASSERT_EQ(m_jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
    }

    virtual void TearDown() override
    {
        m_jobSystem.shutdown();
    }

    /// @brief Spawns `count` moving entities, enough to fill several chunks.
    void spawnMany(const UInt32 count)
    {
        for (UInt32 i = 0u; i < count; ++i)
        {
            spawn(m_world, 0.0f, true, false);
        }
    }

    World m_world;
    gp::thread::JobSystem m_jobSystem{};
};

}   // namespace

TEST(QueryParallelSerialTest, WithoutJobSystemVisitsEveryChunkOnceOnWorkerZero)
{
    World world;
    for (UInt32 i = 0u; i < 3000u; ++i)
    {
        spawn(world, 0.0f, true, false);
    }
    Query query = world.query<With<Position, const Velocity>>();
    EXPECT_EQ(Query::getWorkerSlotCount(nullptr), 1u);

    UInt32 visitedRows = 0u;
    UInt32 maxWorker = 0u;
    query.forEachChunkParallel(
        nullptr,
        ChangeVersion{ 0u },
        [&visitedRows, &maxWorker](ChunkView& chunk, const UInt32 workerIndex) -> void
    {
        visitedRows += chunk.getCount();
        maxWorker = (workerIndex > maxWorker) ? workerIndex : maxWorker;
    }
    );
    EXPECT_EQ(visitedRows, 3000u);
    EXPECT_EQ(maxWorker, 0u);
}

TEST(QueryParallelSerialTest, UninitializedJobSystemRunsSerially)
{
    gp::thread::JobSystem idle{};
    EXPECT_EQ(Query::getWorkerSlotCount(&idle), 1u);

    World world;
    spawn(world, 0.0f, true, false);
    spawn(world, 0.0f, false, false);
    Query query = world.query<With<Position>>();
    UInt32 visitedRows = 0u;
    query.forEachChunkParallel(
        &idle,
        ChangeVersion{ 0u },
        [&visitedRows](ChunkView& chunk, const UInt32 workerIndex) -> void
    {
        EXPECT_EQ(workerIndex, 0u);
        visitedRows += chunk.getCount();
    }
    );
    EXPECT_EQ(visitedRows, 2u);
}

TEST(QueryParallelSerialTest, EmptyQueryNeverCallsBack)
{
    World world;
    Query query = world.query<With<Position>>();
    bool wasCalled = false;
    query.forEachChunkParallel(
        nullptr,
        ChangeVersion{ 0u },
        [&wasCalled](ChunkView&, const UInt32) -> void
    {
        wasCalled = true;
    }
    );
    EXPECT_FALSE(wasCalled);
}

TEST_F(ParallelQueryTest, EveryChunkIsWrittenExactlyOnceAcrossWorkers)
{
    constexpr UInt32 kEntityCount = 20000u;
    spawnMany(kEntityCount);
    Query query = m_world.query<With<Position, const Velocity>>();
    const UInt32 slotCount = Query::getWorkerSlotCount(&m_jobSystem);
    EXPECT_EQ(slotCount, m_jobSystem.getTotalWorkerSlotCount());

    gp::thread::Atomic<UInt32> visitedRows{ 0u };
    gp::thread::Atomic<UInt32> badWorkerCount{ 0u };
    query.forEachChunkParallel(
        &m_jobSystem,
        ChangeVersion{ 0u },
        [&visitedRows, &badWorkerCount, slotCount](ChunkView& chunk, const UInt32 workerIndex) -> void
    {
        if (workerIndex >= slotCount)
        {
            badWorkerCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);
        }
        const gp::VectorView<Position> positions = chunk.write<Position>();
        const gp::ConstVectorView<Velocity> velocities = chunk.read<Velocity>();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            positions[row].x += velocities[row].dx;
        }
        visitedRows.fetchAdd(chunk.getCount(), gp::MemoryOrder::Relaxed);
    }
    );

    EXPECT_EQ(visitedRows.load(gp::MemoryOrder::Acquire), kEntityCount);
    EXPECT_EQ(badWorkerCount.load(gp::MemoryOrder::Acquire), 0u);
    // A chunk visited twice would show `x == 2`, a skipped one `x == 0`.
    query.forEachChunk(
        [](ChunkView& chunk) -> void
    {
        for (const Position& position: chunk.read<Position>())
        {
            EXPECT_FLOAT_EQ(position.x, 1.0f);
        }
    }
    );
}

TEST_F(ParallelQueryTest, ChangeFilterSkipsUntouchedChunks)
{
    spawnMany(5000u);
    const Entity touched = spawn(m_world, 0.0f, true, false);
    Query query = m_world.query<With<const Position>, Changed<Position>>();
    const ChangeVersion seen = m_world.getVersion();
    m_world.incrementVersion();
    m_world.getMutable<Position>(touched)->x = 9.0f;

    gp::thread::Atomic<UInt32> visitedChunks{ 0u };
    gp::thread::Atomic<UInt32> visitedRows{ 0u };
    query.forEachChunkParallel(
        &m_jobSystem,
        seen,
        [&visitedChunks, &visitedRows](ChunkView& chunk, const UInt32) -> void
    {
        visitedChunks.fetchAdd(1u, gp::MemoryOrder::Relaxed);
        visitedRows.fetchAdd(chunk.getCount(), gp::MemoryOrder::Relaxed);
    }
    );
    EXPECT_EQ(visitedChunks.load(gp::MemoryOrder::Acquire), 1u);
    EXPECT_LT(visitedRows.load(gp::MemoryOrder::Acquire), 5001u);
}

TEST_F(ParallelQueryTest, WriteStampsTheVersionOfEveryVisitedChunk)
{
    spawnMany(4000u);
    Query writer = m_world.query<With<Position>>();
    Query watcher = m_world.query<With<const Position>, Changed<Position>>();
    const ChangeVersion seen = m_world.getVersion();
    m_world.incrementVersion();

    writer.forEachChunkParallel(
        &m_jobSystem,
        ChangeVersion{ 0u },
        [](ChunkView& chunk, const UInt32) -> void
    {
        static_cast<void>(chunk.write<Position>());
    }
    );
    EXPECT_EQ(watcher.getEntityCount(), 4000u);
    UInt32 changedRows = 0u;
    watcher.forEachChunk(
        seen,
        [&changedRows](ChunkView& chunk) -> void
    {
        changedRows += chunk.getCount();
    }
    );
    EXPECT_EQ(changedRows, 4000u);
}

}   // namespace gp::ecs::tests
