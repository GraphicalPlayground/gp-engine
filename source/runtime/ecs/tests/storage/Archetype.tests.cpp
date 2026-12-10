// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "storage/Archetype.hpp"
#include "component/ComponentRegistry.hpp"
#include "component/ComponentSet.hpp"
#include "containers/arrays/Vector.hpp"
#include "storage/Chunk.hpp"
#include "storage/ChunkAllocator.hpp"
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

struct alignas(16) Velocity
{
    Float32 value[4]{};
};

GP_ECS_COMPONENT(Velocity);

struct Health
{
    UInt8 value{ 0u };
};

GP_ECS_COMPONENT(Health);

struct LargeBlob
{
    UInt8 bytes[4000]{};
};

GP_ECS_COMPONENT(LargeBlob);

/// @brief Registry + allocator pair shared by the tests; ids are Position 0, Velocity 1, Health 2, LargeBlob 3.
class ArchetypeTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_position = m_registry.registerComponent<Position>();
        m_velocity = m_registry.registerComponent<Velocity>();
        m_health = m_registry.registerComponent<Health>();
        m_largeBlob = m_registry.registerComponent<LargeBlob>();
    }

    ComponentSet makeSignature(const gp::Vector<ComponentId>& ids) const
    {
        ComponentSet signature;
        for (const ComponentId id: ids)
        {
            signature.set(id);
        }
        return signature;
    }

    /// @brief Checks the layout invariants of an archetype independently of how it computed them.
    void expectValidLayout(const Archetype& archetype) const
    {
        const UInt32 capacity = archetype.getChunkCapacity();
        ASSERT_GT(capacity, 0u);

        UInt64 previousEnd = kChunkHeaderSizeBytes + static_cast<UInt64>(capacity) * sizeof(Entity);
        UInt64 nextCapacityEnd = kChunkHeaderSizeBytes + static_cast<UInt64>(capacity + 1u) * sizeof(Entity);
        for (const ArchetypeColumn& column: archetype.getColumns())
        {
            EXPECT_EQ(column.offset % kComponentColumnAlignment, 0u);
            EXPECT_GE(column.offset, previousEnd);
            EXPECT_LT(column.offset - previousEnd, kComponentColumnAlignment);
            previousEnd = column.offset + static_cast<UInt64>(capacity) * column.size;

            nextCapacityEnd =
                (nextCapacityEnd + kComponentColumnAlignment - 1u) & ~UInt64{ kComponentColumnAlignment - 1u };
            nextCapacityEnd += static_cast<UInt64>(capacity + 1u) * column.size;
        }

        EXPECT_LE(previousEnd, kChunkSizeBytes) << "Columns overflow the chunk.";
        EXPECT_GT(nextCapacityEnd, kChunkSizeBytes) << "Capacity is not maximal: one more row would still fit.";
    }

    ComponentRegistry m_registry;
    ChunkAllocator m_allocator{ 4u };
    ComponentId m_position{ kInvalidComponentId };
    ComponentId m_velocity{ kInvalidComponentId };
    ComponentId m_health{ kInvalidComponentId };
    ComponentId m_largeBlob{ kInvalidComponentId };
};

Entity makeEntity(const UInt32 index)
{
    return Entity{ index, 1u };
}

}   // namespace

static_assert(kChunkHeaderSizeBytes % kComponentColumnAlignment == 0u);
static_assert(sizeof(Chunk) <= kChunkHeaderSizeBytes);

TEST_F(ArchetypeTest, CapacityMatchesHandComputedLayout)
{
    // Header 192 B; row = 8 (Entity) + 12 (Position) + 16 (Velocity) = 36 B; (16384 - 192) / 36 = 449 ignores padding.
    // At 449 rows: Entity ends at 3784 -> Position at 3840 ends at 9228 -> Velocity at 9280 ends at 16464 > 16384.
    // At 448 rows: Entity ends at 3776 -> Position at 3776 ends at 9152 -> Velocity at 9152 ends at 16320. Fits.
    const Archetype archetype(0u, makeSignature({ m_position, m_velocity }), m_registry, m_allocator);

    EXPECT_EQ(kChunkHeaderSizeBytes, 192u);
    EXPECT_EQ(archetype.getChunkCapacity(), 448u);
    ASSERT_EQ(archetype.getColumnCount(), 2u);
    EXPECT_EQ(archetype.getColumns()[0].componentId, m_position);
    EXPECT_EQ(archetype.getColumns()[0].offset, 3776u);
    EXPECT_EQ(archetype.getColumns()[1].componentId, m_velocity);
    EXPECT_EQ(archetype.getColumns()[1].offset, 9152u);
    expectValidLayout(archetype);
}

TEST_F(ArchetypeTest, CapacityIsMaximalAndAlignedForEverySignature)
{
    const gp::Vector<gp::Vector<ComponentId>> signatures = {
        {},
        { m_health },
        { m_position, m_health },
        { m_position, m_velocity, m_health },
        { m_largeBlob },
        { m_largeBlob, m_health, m_velocity },
    };

    for (const gp::Vector<ComponentId>& ids: signatures)
    {
        const Archetype archetype(0u, makeSignature(ids), m_registry, m_allocator);
        expectValidLayout(archetype);
    }

    const Archetype empty(0u, ComponentSet{}, m_registry, m_allocator);
    EXPECT_EQ(empty.getChunkCapacity(), (kChunkSizeBytes - kChunkHeaderSizeBytes) / sizeof(Entity));

    const Archetype large(0u, makeSignature({ m_largeBlob }), m_registry, m_allocator);
    EXPECT_EQ(large.getChunkCapacity(), 4u);   // Entity ends at 224 -> blob at 256 ends at 16256.
}

TEST_F(ArchetypeTest, ColumnsAreCacheLineAlignedInMemory)
{
    Archetype archetype(0u, makeSignature({ m_position, m_velocity, m_health }), m_registry, m_allocator);
    const ChunkRow location = archetype.addRow(makeEntity(0u), 1u);
    ASSERT_NE(location.chunk, nullptr);

    EXPECT_EQ(reinterpret_cast<UIntPtr>(location.chunk) % kComponentColumnAlignment, 0u);
    EXPECT_EQ(reinterpret_cast<UIntPtr>(archetype.getEntities(*location.chunk)) % kComponentColumnAlignment, 0u);
    for (UInt32 column = 0u; column < archetype.getColumnCount(); ++column)
    {
        EXPECT_EQ(
            reinterpret_cast<UIntPtr>(archetype.getColumnData(*location.chunk, column)) % kComponentColumnAlignment, 0u
        );
    }

    (void)archetype.removeRow(location, 1u);
}

TEST_F(ArchetypeTest, FindColumnResolvesSignatureComponentsOnly)
{
    const Archetype archetype(0u, makeSignature({ m_velocity, m_health }), m_registry, m_allocator);

    EXPECT_EQ(archetype.findColumn(m_velocity), 0u);
    EXPECT_EQ(archetype.findColumn(m_health), 1u);
    EXPECT_EQ(archetype.findColumn(m_position), Archetype::kInvalidColumn);
    EXPECT_EQ(archetype.findColumn(kInvalidComponentId), Archetype::kInvalidColumn) << "Out-of-range id is safe.";
}

TEST_F(ArchetypeTest, SwapRemoveKeepsEntityRowMappingConsistent)
{
    constexpr UInt32 kEntityCount = 1000u;   // Three chunks at 448 rows each.

    Archetype archetype(0u, makeSignature({ m_position, m_velocity }), m_registry, m_allocator);
    const UInt32 positionColumn = archetype.findColumn(m_position);

    // Reference model: where the caller (the future EntityRegistry) believes each entity lives.
    gp::Vector<ChunkRow> locations(kEntityCount);
    gp::Vector<bool> isAlive(kEntityCount, true);
    for (UInt32 i = 0u; i < kEntityCount; ++i)
    {
        locations[i] = archetype.addRow(makeEntity(i), 1u);
        ASSERT_NE(locations[i].chunk, nullptr);
        Position* const positions =
            static_cast<Position*>(archetype.getColumnData(*locations[i].chunk, positionColumn));
        positions[locations[i].row].x = static_cast<Float32>(i);
    }
    EXPECT_EQ(archetype.getChunks().size(), 3u);

    UInt32 aliveCount = kEntityCount;
    UInt32 seed = 12345u;
    for (UInt32 step = 0u; step < kEntityCount; ++step)
    {
        seed = seed * 1664525u + 1013904223u;   // Numerical Recipes LCG: deterministic removal order.
        UInt32 victim = seed % kEntityCount;
        while (!isAlive[victim])
        {
            victim = (victim + 1u) % kEntityCount;
        }

        const Entity moved = archetype.removeRow(locations[victim], 2u);
        if (moved.isValid())
        {
            locations[moved.index] = locations[victim];
        }
        isAlive[victim] = false;
        --aliveCount;

        if (step % 97u != 0u && aliveCount != 0u)
        {
            continue;   // Full verification is O(n); sample it.
        }

        ASSERT_EQ(archetype.getEntityCount(), aliveCount);
        const UInt32 capacity = archetype.getChunkCapacity();
        ASSERT_EQ(archetype.getChunks().size(), (aliveCount + capacity - 1u) / capacity);
        ASSERT_EQ(m_allocator.getAllocatedCount(), archetype.getChunks().size());
        for (UInt32 chunk = 0u; chunk + 1u < archetype.getChunks().size(); ++chunk)
        {
            ASSERT_EQ(archetype.getChunks()[chunk]->count, capacity) << "Only the last chunk may be partial.";
        }

        for (UInt32 i = 0u; i < kEntityCount; ++i)
        {
            if (!isAlive[i])
            {
                continue;
            }
            Chunk& chunk = *locations[i].chunk;
            ASSERT_LT(locations[i].row, chunk.count);
            ASSERT_EQ(archetype.getEntities(chunk)[locations[i].row], makeEntity(i));
            const Position* const positions =
                static_cast<const Position*>(archetype.getColumnData(chunk, positionColumn));
            ASSERT_FLOAT_EQ(positions[locations[i].row].x, static_cast<Float32>(i));
        }
    }

    EXPECT_EQ(archetype.getEntityCount(), 0u);
    EXPECT_TRUE(archetype.getChunks().isEmpty());
    EXPECT_EQ(m_allocator.getAllocatedCount(), 0u);
}

TEST_F(ArchetypeTest, RemovingLastRowMovesNothing)
{
    Archetype archetype(0u, makeSignature({ m_health }), m_registry, m_allocator);
    (void)archetype.addRow(makeEntity(0u), 1u);
    const ChunkRow last = archetype.addRow(makeEntity(1u), 1u);

    EXPECT_FALSE(archetype.removeRow(last, 1u).isValid());
    EXPECT_EQ(archetype.getEntityCount(), 1u);
}

TEST_F(ArchetypeTest, RowWritesStampColumnVersions)
{
    Archetype archetype(0u, makeSignature({ m_position, m_health }), m_registry, m_allocator);
    const ChunkRow first = archetype.addRow(makeEntity(0u), 3u);
    (void)archetype.addRow(makeEntity(1u), 5u);

    EXPECT_EQ(first.chunk->columnVersions[0], 5u);
    EXPECT_EQ(first.chunk->columnVersions[1], 5u);
    EXPECT_EQ(first.chunk->columnVersions[2], 0u) << "Columns past the signature stay untouched.";

    // A swap-back writes the moved row into the hole, so the receiving chunk counts as changed.
    EXPECT_EQ(archetype.removeRow(first, 9u), makeEntity(1u));
    EXPECT_EQ(first.chunk->columnVersions[0], 9u);

    first.chunk->markColumnWritten(0u, 4u);
    EXPECT_EQ(first.chunk->columnVersions[0], 9u) << "Versions never move backwards.";
}

TEST(ChunkAllocatorTest, GrowsByPagesAndReusesFreedChunks)
{
    ChunkAllocator allocator(2u);
    EXPECT_EQ(allocator.getPageCount(), 0u);

    void* const first = allocator.allocate();
    void* const second = allocator.allocate();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(allocator.getPageCount(), 1u);

    void* const third = allocator.allocate();
    ASSERT_NE(third, nullptr);
    EXPECT_EQ(allocator.getPageCount(), 2u);
    EXPECT_EQ(allocator.getAllocatedCount(), 3u);
    EXPECT_EQ(reinterpret_cast<UIntPtr>(third) % kComponentColumnAlignment, 0u);

    allocator.free(first);
    void* const reused = allocator.allocate();
    EXPECT_EQ(reused, first);
    EXPECT_EQ(allocator.getPageCount(), 2u);

    allocator.free(reused);
    allocator.free(second);
    allocator.free(third);
    EXPECT_EQ(allocator.getAllocatedCount(), 0u);
}

}   // namespace gp::ecs::tests
