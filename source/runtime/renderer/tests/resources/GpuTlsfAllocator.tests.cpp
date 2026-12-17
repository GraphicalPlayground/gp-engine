// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuTlsfAllocator.hpp"
#include "containers/arrays/Vector.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Replays `moves` on a byte image the way `GpuTlsfCopy.hlsl` does (in order, forward copy per move).
void replayMoves(gp::Vector<UInt8>& image, const gp::Vector<GpuTlsfMove>& moves)
{
    for (const GpuTlsfMove& move: moves)
    {
        for (UInt32 i = 0u; i < move.size; ++i)
        {
            image[move.dstOffset + i] = image[move.srcOffset + i];
        }
    }
}

/// @brief Writes a byte pattern unique to `handle` over its live range.
void stamp(gp::Vector<UInt8>& image, const GpuTlsfAllocator& allocator, const GpuTlsfHandle handle)
{
    const UInt32 offset = allocator.getOffset(handle);
    for (UInt32 i = 0u; i < allocator.getSize(handle); ++i)
    {
        image[offset + i] = static_cast<UInt8>((handle * 37u + i) & 0xFFu);
    }
}

/// @brief Returns whether the range of `handle` still carries its `stamp()` pattern.
[[nodiscard]] bool
    isStampIntact(const gp::Vector<UInt8>& image, const GpuTlsfAllocator& allocator, GpuTlsfHandle handle)
{
    const UInt32 offset = allocator.getOffset(handle);
    for (UInt32 i = 0u; i < allocator.getSize(handle); ++i)
    {
        if (image[offset + i] != static_cast<UInt8>((handle * 37u + i) & 0xFFu))
        {
            return false;
        }
    }
    return true;
}

}   // namespace

TEST(GpuTlsfAllocatorTest, AllocateAlignsSizesAndTracksTheExtent)
{
    GpuTlsfAllocator allocator(4096u, 4u, 16u);
    EXPECT_EQ(allocator.getUsedExtent(), 0u);
    EXPECT_FLOAT_EQ(allocator.getFragmentation(), 0.0f);

    const GpuTlsfHandle a = allocator.allocate(20u);
    const GpuTlsfHandle b = allocator.allocate(16u);
    ASSERT_NE(a, kInvalidGpuTlsfHandle);
    ASSERT_NE(b, kInvalidGpuTlsfHandle);
    EXPECT_EQ(allocator.getSize(a), 32u);
    EXPECT_EQ(allocator.getOffset(a), 0u);
    EXPECT_EQ(allocator.getOffset(b), 32u);
    EXPECT_EQ(allocator.getUsedExtent(), 48u);
    EXPECT_EQ(allocator.getAllocatedBytes(), 48u);
    EXPECT_EQ(allocator.getAllocationCount(), 2u);
    EXPECT_EQ(allocator.getCapacity(), 4096u);
}

TEST(GpuTlsfAllocatorTest, RejectsEmptyOversizedAndDeadHandles)
{
    GpuTlsfAllocator allocator(256u, 4u);
    EXPECT_EQ(allocator.allocate(0u), kInvalidGpuTlsfHandle);
    EXPECT_EQ(allocator.allocate(512u), kInvalidGpuTlsfHandle);
    EXPECT_EQ(allocator.getOffset(7u), 0xFFFFFFFFu);
    EXPECT_EQ(allocator.getSize(kInvalidGpuTlsfHandle), 0u);

    const GpuTlsfHandle handle = allocator.allocate(64u);
    allocator.free(handle);
    allocator.free(handle);   // Double free is ignored.
    EXPECT_EQ(allocator.getAllocationCount(), 0u);
    EXPECT_EQ(allocator.getAllocatedBytes(), 0u);
    EXPECT_EQ(allocator.getOffset(handle), 0xFFFFFFFFu);
}

TEST(GpuTlsfAllocatorTest, FreedHandlesAreRecycled)
{
    GpuTlsfAllocator allocator(256u, 4u);
    const GpuTlsfHandle first = allocator.allocate(16u);
    allocator.free(first);
    EXPECT_EQ(allocator.allocate(32u), first);
}

TEST(GpuTlsfAllocatorTest, NodeBudgetDoublesWithoutMovingLiveRanges)
{
    GpuTlsfAllocator allocator(64u * 1024u, 2u);
    gp::Vector<GpuTlsfHandle> handles{};
    for (UInt32 i = 0u; i < 64u; ++i)
    {
        handles.pushBack(allocator.allocate(16u));
        ASSERT_NE(handles.back(), kInvalidGpuTlsfHandle);
    }
    for (UInt32 i = 0u; i < 64u; ++i)
    {
        EXPECT_EQ(allocator.getOffset(handles[i]), i * 16u);
    }
}

TEST(GpuTlsfAllocatorTest, GrowKeepsOffsetsAndAddsSpace)
{
    GpuTlsfAllocator allocator(64u, 4u);
    const GpuTlsfHandle a = allocator.allocate(32u);
    const GpuTlsfHandle b = allocator.allocate(32u);
    EXPECT_EQ(allocator.allocate(16u), kInvalidGpuTlsfHandle);

    allocator.grow(32u);   // Shrinking is ignored.
    EXPECT_EQ(allocator.getCapacity(), 64u);
    allocator.grow(256u);
    EXPECT_EQ(allocator.getCapacity(), 256u);
    EXPECT_EQ(allocator.getOffset(a), 0u);
    EXPECT_EQ(allocator.getOffset(b), 32u);
    const GpuTlsfHandle c = allocator.allocate(128u);
    EXPECT_EQ(allocator.getOffset(c), 64u);
}

TEST(GpuTlsfAllocatorTest, CompactPacksLeftAndReportsOverlappingMoves)
{
    GpuTlsfAllocator allocator(1024u, 8u);
    const GpuTlsfHandle a = allocator.allocate(64u);    // [0, 64)
    const GpuTlsfHandle b = allocator.allocate(32u);    // [64, 96)
    const GpuTlsfHandle c = allocator.allocate(128u);   // [96, 224)
    allocator.free(a);
    EXPECT_EQ(allocator.getUsedExtent(), 224u);
    EXPECT_FLOAT_EQ(allocator.getFragmentation(), 1.0f - 160.0f / 224.0f);

    gp::Vector<GpuTlsfMove> moves{};
    EXPECT_EQ(allocator.compact(1024u, moves), 160u);
    ASSERT_EQ(moves.size(), 2u);
    EXPECT_EQ(moves[0].srcOffset, 64u);
    EXPECT_EQ(moves[0].dstOffset, 0u);
    EXPECT_EQ(moves[0].size, 32u);
    EXPECT_EQ(moves[1].srcOffset, 96u);
    EXPECT_EQ(moves[1].dstOffset, 32u);   // Overlaps its own source [96, 224).
    EXPECT_EQ(moves[1].size, 128u);
    EXPECT_EQ(allocator.getOffset(b), 0u);
    EXPECT_EQ(allocator.getOffset(c), 32u);
    EXPECT_EQ(allocator.getUsedExtent(), 160u);
    EXPECT_FLOAT_EQ(allocator.getFragmentation(), 0.0f);

    // Packed: nothing left to move, and the freed tail is allocatable again.
    EXPECT_EQ(allocator.compact(1024u, moves), 0u);
    EXPECT_TRUE(moves.isEmpty());
    EXPECT_EQ(allocator.getOffset(allocator.allocate(512u)), 160u);
}

TEST(GpuTlsfAllocatorTest, CompactStopsAtTheBudgetAsAnAddressOrderPrefix)
{
    GpuTlsfAllocator allocator(1024u, 8u);
    const GpuTlsfHandle hole = allocator.allocate(16u);
    const GpuTlsfHandle small = allocator.allocate(32u);
    const GpuTlsfHandle large = allocator.allocate(256u);
    const GpuTlsfHandle tail = allocator.allocate(16u);
    allocator.free(hole);

    gp::Vector<GpuTlsfMove> moves{};
    EXPECT_EQ(allocator.compact(64u, moves), 32u);   // `large` does not fit the rest, so `tail` waits too.
    ASSERT_EQ(moves.size(), 1u);
    EXPECT_EQ(allocator.getOffset(small), 0u);
    EXPECT_EQ(allocator.getOffset(large), 48u);
    EXPECT_EQ(allocator.getOffset(tail), 304u);

    EXPECT_EQ(allocator.compact(0u, moves), 0u);
    EXPECT_TRUE(moves.isEmpty());
}

TEST(GpuTlsfAllocatorTest, ReplayingRandomCompactionsPreservesEveryRange)
{
    constexpr UInt32 kCapacity = 16u * 1024u;
    GpuTlsfAllocator allocator(kCapacity, 4u);
    gp::Vector<UInt8> image{};
    image.resize(kCapacity);
    gp::Vector<GpuTlsfHandle> live{};
    gp::Vector<GpuTlsfMove> moves{};

    UInt32 seed = 0x9E3779B9u;
    const auto nextRandom = [&seed]() -> UInt32
    {
        seed ^= seed << 13u;
        seed ^= seed >> 17u;
        seed ^= seed << 5u;
        return seed;
    };
    for (UInt32 step = 0u; step < 400u; ++step)
    {
        if (!live.isEmpty() && (nextRandom() % 3u) == 0u)
        {
            const UInt32 victim = nextRandom() % static_cast<UInt32>(live.size());
            allocator.free(live[victim]);
            live[victim] = live.back();
            live.popBack();
        }
        else
        {
            const GpuTlsfHandle handle = allocator.allocate(16u + (nextRandom() % 256u));
            if (handle != kInvalidGpuTlsfHandle)
            {
                stamp(image, allocator, handle);
                live.pushBack(handle);
            }
        }
        if ((step % 25u) == 0u)
        {
            allocator.compact(512u + (nextRandom() % 2048u), moves);
            replayMoves(image, moves);
            for (const GpuTlsfHandle handle: live)
            {
                ASSERT_TRUE(isStampIntact(image, allocator, handle)) << "step " << step << " handle " << handle;
            }
        }
    }

    allocator.compact(kCapacity, moves);
    replayMoves(image, moves);
    EXPECT_EQ(allocator.getUsedExtent(), allocator.getAllocatedBytes());
    for (const GpuTlsfHandle handle: live)
    {
        EXPECT_TRUE(isStampIntact(image, allocator, handle));
    }
}

}   // namespace gp::renderer::tests
