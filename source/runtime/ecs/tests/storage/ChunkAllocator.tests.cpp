// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "storage/ChunkAllocator.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include <gtest/gtest.h>

namespace gp::ecs::tests
{

TEST(ChunkAllocatorTest, AllocatesAlignedBlocksAndAddsPagesOnlyWhenFull)
{
    ChunkAllocator allocator(4u);
    EXPECT_EQ(allocator.getPageCount(), 0u);

    gp::Vector<void*> chunks;
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        void* const chunk = allocator.allocate();
        ASSERT_NE(chunk, nullptr);
        EXPECT_EQ(reinterpret_cast<UIntPtr>(chunk) % kComponentColumnAlignment, 0u);
        chunks.pushBack(chunk);
    }
    EXPECT_EQ(allocator.getPageCount(), 1u);

    chunks.pushBack(allocator.allocate());
    EXPECT_EQ(allocator.getPageCount(), 2u);
    EXPECT_EQ(allocator.getAllocatedCount(), 5u);

    for (void* const chunk: chunks)
    {
        allocator.free(chunk);
    }
    EXPECT_EQ(allocator.getAllocatedCount(), 0u);
}

TEST(ChunkAllocatorTest, FreedBlockIsReusedFromTheFirstPageWithSpace)
{
    ChunkAllocator allocator(2u);
    void* const a = allocator.allocate();
    void* const b = allocator.allocate();
    void* const c = allocator.allocate();   // Page 1.
    ASSERT_EQ(allocator.getPageCount(), 2u);

    allocator.free(a);   // Page 0 regains a free block: the mask must pick it before page 1.
    void* const reused = allocator.allocate();
    EXPECT_EQ(reused, a);
    EXPECT_EQ(allocator.findPage(reused), 0u);
    EXPECT_EQ(allocator.getPageCount(), 2u);

    allocator.free(reused);
    allocator.free(b);
    allocator.free(c);
}

TEST(ChunkAllocatorTest, FindPageResolvesEveryBlockToItsOwnPage)
{
    // 3 chunks per page: the page size is not a power of two, so slabs straddle directory buckets unevenly.
    ChunkAllocator allocator(3u);
    gp::Vector<void*> chunks;
    for (UInt32 i = 0u; i < 30u; ++i)
    {
        chunks.pushBack(allocator.allocate());
    }
    ASSERT_EQ(allocator.getPageCount(), 10u);

    for (UInt32 i = 0u; i < chunks.size(); ++i)
    {
        const UInt32 page = allocator.findPage(chunks[i]);
        ASSERT_NE(page, ChunkAllocator::kInvalidPage);
        // Every byte of the block resolves to the same page.
        const UInt8* const last = static_cast<const UInt8*>(chunks[i]) + kChunkSizeBytes - 1u;
        EXPECT_EQ(allocator.findPage(last), page);
        // Blocks from one allocation run share pages three by three.
        EXPECT_EQ(allocator.findPage(chunks[(i / 3u) * 3u]), page);
    }

    for (void* const chunk: chunks)
    {
        allocator.free(chunk);
    }
}

TEST(ChunkAllocatorTest, ForeignAndNullPointersAreRejected)
{
    ChunkAllocator allocator;
    const UInt32 local = 0u;
    EXPECT_EQ(allocator.findPage(&local), ChunkAllocator::kInvalidPage);

    void* const chunk = allocator.allocate();
    EXPECT_EQ(allocator.findPage(&local), ChunkAllocator::kInvalidPage);
    allocator.free(nullptr);   // Ignored.
    EXPECT_EQ(allocator.getAllocatedCount(), 1u);
    allocator.free(chunk);
}

TEST(ChunkAllocatorTest, ChurnKeepsThePageCountAtTheHighWaterMark)
{
    ChunkAllocator allocator(8u);
    gp::Vector<void*> chunks;
    for (UInt32 i = 0u; i < 64u; ++i)
    {
        chunks.pushBack(allocator.allocate());
    }
    const UInt32 pagesAtPeak = allocator.getPageCount();
    for (UInt32 round = 0u; round < 16u; ++round)
    {
        // Free every other block, then refill: the free mask must route every refill to an existing page.
        for (UInt32 i = round % 2u; i < chunks.size(); i += 2u)
        {
            allocator.free(chunks[i]);
        }
        for (UInt32 i = round % 2u; i < chunks.size(); i += 2u)
        {
            chunks[i] = allocator.allocate();
            ASSERT_NE(chunks[i], nullptr);
        }
    }
    EXPECT_EQ(allocator.getPageCount(), pagesAtPeak);
    EXPECT_EQ(allocator.getAllocatedCount(), 64u);
    for (void* const chunk: chunks)
    {
        allocator.free(chunk);
    }
}

}   // namespace gp::ecs::tests
