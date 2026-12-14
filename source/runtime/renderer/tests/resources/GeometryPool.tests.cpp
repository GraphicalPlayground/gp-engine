// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GeometryPool.hpp"
#include "../support/RendererTestRHI.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Small pool: required streams + `UV1`, both index formats, meshlets; `Color` and `Skin` not pooled.
GeometryPoolDesc makeTestDesc()
{
    GeometryPoolDesc desc{};
    const UInt32 capacities[kGeometryArenaCount]{ 64u, 64u, 64u, 64u, 0u, 0u, 256u, 256u, 8u, 0u, 128u, 128u };
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        desc.capacities[i] = capacities[i];
    }
    desc.maxAllocations = 16u;
    return desc;
}

/// @brief Layout of a mesh with the required streams and the given counts.
rendercore::MeshLayoutHeader makeLayout(
    const UInt32 vertexCount,
    const UInt32 indexCount,
    const rendercore::IndexFormat indexFormat,
    const UInt32 meshletCount = 0u,
    const UInt32 meshletVertexCount = 0u,
    const UInt32 meshletTriangleByteCount = 0u
)
{
    rendercore::MeshLayoutHeader layout{};
    layout.vertexCount = vertexCount;
    layout.indexCount = indexCount;
    layout.indexFormat = indexFormat;
    layout.meshletCount = meshletCount;
    layout.meshletVertexCount = meshletVertexCount;
    layout.meshletTriangleByteCount = meshletTriangleByteCount;
    return layout;
}

/// @brief Returns the free space of an arena.
UInt32 getFreeSpace(const GeometryPool& pool, const GeometryArena arena)
{
    return pool.getStorageReport(arena).totalFreeSpace;
}

/// @brief Null RHI behind `ValidationRHI`; each test's pool is destroyed before the RHI shuts down.
class GeometryPoolTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
    }

    ValidationRHIScope m_rhi{};
};

}   // namespace

TEST_F(GeometryPoolTest, CreatesOneBufferPerPooledArena)
{
    {
        const GeometryPool pool(makeTestDesc());

        ASSERT_NE(pool.getBuffer(GeometryArena::Position), nullptr);
        EXPECT_EQ(pool.getBuffer(GeometryArena::Position)->getSize(), 64u * 12u);
        ASSERT_NE(pool.getBuffer(GeometryArena::TangentFrame), nullptr);
        EXPECT_EQ(pool.getBuffer(GeometryArena::TangentFrame)->getSize(), 64u * 8u);
        ASSERT_NE(pool.getBuffer(GeometryArena::Index16), nullptr);
        EXPECT_EQ(pool.getBuffer(GeometryArena::Index16)->getSize(), 256u * 2u);
        ASSERT_NE(pool.getBuffer(GeometryArena::Index32), nullptr);
        EXPECT_EQ(pool.getBuffer(GeometryArena::Index32)->getSize(), 256u * 4u);

        // Bounds are sized from the `Meshlet` capacity and share its allocator.
        ASSERT_NE(pool.getBuffer(GeometryArena::MeshletBounds), nullptr);
        EXPECT_EQ(pool.getBuffer(GeometryArena::MeshletBounds)->getSize(), 8u * 32u);
        EXPECT_EQ(getFreeSpace(pool, GeometryArena::MeshletBounds), 8u);

        EXPECT_EQ(pool.getBuffer(GeometryArena::Color), nullptr);
        EXPECT_EQ(pool.getBuffer(GeometryArena::Skin), nullptr);
        EXPECT_EQ(getFreeSpace(pool, GeometryArena::Color), 0u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GeometryPoolTest, AllocatePacksMeshesAndFillsStreamTable)
{
    GeometryPool pool(makeTestDesc());

    GeometryAllocation first{};
    ASSERT_TRUE(pool.allocate(makeLayout(10u, 30u, rendercore::IndexFormat::UInt16, 2u, 12u, 10u), first));
    EXPECT_TRUE(first.isValid());
    const rendercore::MeshStreamTable& a = first.streamTable;
    EXPECT_EQ(a.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)], 0u);
    EXPECT_EQ(a.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)], 0u);
    EXPECT_EQ(a.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV0)], 0u);
    EXPECT_EQ(a.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV1)], rendercore::kInvalidStreamOffset);
    EXPECT_EQ(a.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Color)], rendercore::kInvalidStreamOffset);
    EXPECT_EQ(a.indexFormat, rendercore::IndexFormat::UInt16);
    EXPECT_EQ(a.indexOffset, 0u);
    EXPECT_EQ(a.meshletOffset, 0u);
    EXPECT_EQ(a.meshletVertexOffset, 0u);
    EXPECT_EQ(a.meshletTriangleOffset, 0u);

    rendercore::MeshLayoutHeader secondLayout = makeLayout(5u, 6u, rendercore::IndexFormat::UInt32, 1u, 4u, 3u);
    secondLayout.streams = secondLayout.streams | rendercore::VertexStreamMask::UV1;
    GeometryAllocation second{};
    ASSERT_TRUE(pool.allocate(secondLayout, second));
    const rendercore::MeshStreamTable& b = second.streamTable;
    EXPECT_EQ(b.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)], 10u);
    EXPECT_EQ(b.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV1)], 0u);
    // The other format's index arena is untouched: this mesh starts the `UInt32` buffer.
    EXPECT_EQ(b.indexFormat, rendercore::IndexFormat::UInt32);
    EXPECT_EQ(b.indexOffset, 0u);
    EXPECT_EQ(b.meshletOffset, 2u);
    EXPECT_EQ(b.meshletVertexOffset, 12u);
    // 10 triangle bytes round up to three 4-byte units: the next mesh starts at byte 12, still aligned.
    EXPECT_EQ(b.meshletTriangleOffset, 12u);

    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Position), 64u - 15u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Index16), 256u - 30u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Index32), 256u - 6u);

    pool.free(first);
    pool.free(second);
}

TEST_F(GeometryPoolTest, FreeReturnsEveryRange)
{
    GeometryPool pool(makeTestDesc());

    GeometryAllocation allocation{};
    ASSERT_TRUE(pool.allocate(makeLayout(20u, 60u, rendercore::IndexFormat::UInt16, 3u, 20u, 16u), allocation));
    pool.free(allocation);
    EXPECT_FALSE(allocation.isValid());

    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Position), 64u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::TangentFrame), 64u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::UV0), 64u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Index16), 256u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Meshlet), 8u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::MeshletVertex), 128u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::MeshletTriangle), 128u);

    // Freeing twice is a no-op on the invalidated allocation.
    pool.free(allocation);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Position), 64u);

    // Coalesced: the whole arena is one region again.
    GeometryAllocation full{};
    ASSERT_TRUE(pool.allocate(makeLayout(64u, 256u, rendercore::IndexFormat::UInt16), full));
    EXPECT_EQ(full.streamTable.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)], 0u);
    pool.free(full);
}

TEST_F(GeometryPoolTest, FailedAllocationRollsBack)
{
    GeometryPool pool(makeTestDesc());
    GeometryAllocation allocation{};

    // Vertex arenas succeed, then the index arena is too small: the vertex ranges must be given back.
    EXPECT_FALSE(pool.allocate(makeLayout(10u, 300u, rendercore::IndexFormat::UInt16), allocation));
    EXPECT_FALSE(allocation.isValid());
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Position), 64u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::UV0), 64u);

    // A stream the pool does not hold fails the same way.
    rendercore::MeshLayoutHeader colored = makeLayout(10u, 30u, rendercore::IndexFormat::UInt16);
    colored.streams = colored.streams | rendercore::VertexStreamMask::Color;
    EXPECT_FALSE(pool.allocate(colored, allocation));
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Position), 64u);

    // So does a mesh with no positions.
    EXPECT_FALSE(pool.allocate(makeLayout(0u, 3u, rendercore::IndexFormat::UInt16), allocation));
    rendercore::MeshLayoutHeader noPosition = makeLayout(3u, 3u, rendercore::IndexFormat::UInt16);
    noPosition.streams = rendercore::VertexStreamMask::TangentFrame | rendercore::VertexStreamMask::UV0;
    EXPECT_FALSE(pool.allocate(noPosition, allocation));
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::TangentFrame), 64u);
}

TEST_F(GeometryPoolTest, ExposesBufferDeviceAddressesForEveryArena)
{
    {
        const GeometryPool pool(makeTestDesc());
        const GeometryPoolAddresses addresses = pool.getBufferDeviceAddresses();

        for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
        {
            const GeometryArena arena = static_cast<GeometryArena>(i);
            const rhi::resource::Buffer* const buffer = pool.getBuffer(arena);
            const UInt64 expected = (buffer != nullptr) ? buffer->getDeviceAddress() : 0ull;
            EXPECT_EQ(pool.getBufferDeviceAddress(arena), expected);
            if (i < kGeometryPoolBdaArenaCount)
            {
                EXPECT_EQ(addresses.arenas[i], expected);
            }
        }

        EXPECT_EQ(pool.getBufferDeviceAddress(GeometryArena::Color), 0ull);
        EXPECT_EQ(pool.getBufferDeviceAddress(GeometryArena::Skin), 0ull);
        EXPECT_EQ(pool.getBufferDeviceAddress(GeometryArena::Count), 0ull);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GeometryPoolTest, AllocatesAndFreesClusterDagArenasAlongsideDiscreteMeshlets)
{
    GeometryPoolDesc desc = makeTestDesc();
    desc.capacities[static_cast<UInt32>(GeometryArena::ClusterNode)] = 32u;
    desc.capacities[static_cast<UInt32>(GeometryArena::ClusterGroup)] = 16u;

    GeometryPool pool(desc);
    ASSERT_NE(pool.getBuffer(GeometryArena::ClusterNode), nullptr);
    EXPECT_EQ(pool.getBuffer(GeometryArena::ClusterNode)->getSize(), 32u * 32u);
    ASSERT_NE(pool.getBuffer(GeometryArena::ClusterGroup), nullptr);
    EXPECT_EQ(pool.getBuffer(GeometryArena::ClusterGroup)->getSize(), 16u * 48u);
    ASSERT_NE(pool.getBuffer(GeometryArena::ClusterSourceGroup), nullptr);
    EXPECT_EQ(pool.getBuffer(GeometryArena::ClusterSourceGroup)->getSize(), 8u * 4u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::ClusterSourceGroup), 8u);

    ClusterDagAllocationDesc dagDesc{};
    dagDesc.nodeCount = 5u;
    dagDesc.groupCount = 4u;
    dagDesc.clusterCount = 3u;
    dagDesc.clusterVertexCount = 24u;
    dagDesc.clusterTriangleByteCount = 10u;

    GeometryAllocation alloc{};
    ASSERT_TRUE(pool.allocate(makeLayout(12u, 36u, rendercore::IndexFormat::UInt32, 2u, 10u, 6u), alloc, &dagDesc));
    EXPECT_TRUE(alloc.isValid());
    EXPECT_EQ(alloc.ranges[static_cast<UInt32>(GeometryArena::ClusterNode)].offset, 0u);
    EXPECT_EQ(alloc.ranges[static_cast<UInt32>(GeometryArena::ClusterGroup)].offset, 0u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::ClusterNode), 32u - 5u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::ClusterGroup), 16u - 4u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Meshlet), 8u - 5u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::MeshletVertex), 128u - 34u);
    // 6 bytes -> 2 units, 10 bytes -> 3 units => 5 units total.
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::MeshletTriangle), 128u - 5u);

    // Exhausting `ClusterNode` rolls back every arena cleanly.
    ClusterDagAllocationDesc tooBig = dagDesc;
    tooBig.nodeCount = 30u;
    GeometryAllocation failed{};
    EXPECT_FALSE(pool.allocate(makeLayout(4u, 12u, rendercore::IndexFormat::UInt32), failed, &tooBig));
    EXPECT_FALSE(failed.isValid());
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Position), 64u - 12u);

    pool.free(alloc);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::ClusterNode), 32u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::ClusterGroup), 16u);
    EXPECT_EQ(getFreeSpace(pool, GeometryArena::Meshlet), 8u);
}

}   // namespace gp::renderer::tests
