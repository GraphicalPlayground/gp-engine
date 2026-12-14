// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/PageReadCoalescer.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] PageReadItem makeItem(
    const UInt32 vpId,
    const UInt32 meshId,
    const UInt32 localPage,
    const UInt32 priority,
    const UInt64 offset,
    const UInt32 storedSize,
    const UInt32 rawSize
) noexcept
{
    PageReadItem item{};
    item.virtualPageId = vpId;
    item.meshId = meshId;
    item.localPageIndex = localPage;
    item.priority = priority;
    item.fileOffset = offset;
    item.storedSize = storedSize;
    item.rawSize = rawSize;
    item.isCompressed = (storedSize < rawSize);
    return item;
}

}   // namespace

TEST(PageReadCoalescerTest, MergesStrictlyAdjacentPagesOfSameMeshRegardlessOfInputOrder)
{
    gp::Vector<PageReadItem> items{};
    // Out-of-order adjacent pages 3, 1, 2 for mesh 10.
    items.pushBack(makeItem(13u, 10u, 3u, 500u, 1000u + 300u + 400u, 250u, 4096u));
    items.pushBack(makeItem(11u, 10u, 1u, 100u, 1000u, 300u, 4096u));
    items.pushBack(makeItem(12u, 10u, 2u, 200u, 1000u + 300u, 400u, 4096u));

    gp::Vector<CoalescedPageRead> batches{};
    coalescePageReads(items, PageReadCoalesceSettings{}, batches);

    ASSERT_EQ(batches.size(), 1u);
    EXPECT_EQ(batches[0u].meshId, 10u);
    EXPECT_EQ(batches[0u].fileOffset, 1000u);
    EXPECT_EQ(batches[0u].totalBytes, 300u + 400u + 250u);
    EXPECT_EQ(batches[0u].maxPriority, 500u);
    EXPECT_EQ(batches[0u].firstItem, 0u);
    EXPECT_EQ(batches[0u].itemCount, 3u);

    // Items were sorted by offset in place.
    EXPECT_EQ(items[0u].virtualPageId, 11u);
    EXPECT_EQ(items[1u].virtualPageId, 12u);
    EXPECT_EQ(items[2u].virtualPageId, 13u);
}

TEST(PageReadCoalescerTest, SeparatesDifferentMeshesAndNonAdjacentPagesAndOrdersByPriority)
{
    gp::Vector<PageReadItem> items{};
    // Mesh 1: pages at [100, 300) and [500, 700) (gap 200 B -> separate when maxGapBytes == 0).
    items.pushBack(makeItem(1u, 1u, 1u, 100u, 100u, 200u, 4096u));
    items.pushBack(makeItem(2u, 1u, 2u, 900u, 500u, 200u, 4096u));
    // Mesh 2: page at [300, 500) (adjacent offset to mesh 1, but different mesh -> never merged).
    items.pushBack(makeItem(3u, 2u, 1u, 400u, 300u, 200u, 4096u));

    gp::Vector<CoalescedPageRead> batches{};
    coalescePageReads(items, PageReadCoalesceSettings{}, batches);

    ASSERT_EQ(batches.size(), 3u);
    // Ordered by descending priority: 900 -> 400 -> 100.
    EXPECT_EQ(batches[0u].maxPriority, 900u);
    EXPECT_EQ(batches[0u].meshId, 1u);
    EXPECT_EQ(batches[0u].fileOffset, 500u);

    EXPECT_EQ(batches[1u].maxPriority, 400u);
    EXPECT_EQ(batches[1u].meshId, 2u);
    EXPECT_EQ(batches[1u].fileOffset, 300u);

    EXPECT_EQ(batches[2u].maxPriority, 100u);
    EXPECT_EQ(batches[2u].meshId, 1u);
    EXPECT_EQ(batches[2u].fileOffset, 100u);
}

TEST(PageReadCoalescerTest, RespectsMaxBatchBytesAndMaxPagesPerBatch)
{
    gp::Vector<PageReadItem> items{};
    for (UInt32 i = 0u; i < 5u; ++i)
    {
        items.pushBack(makeItem(100u + i, 7u, i + 1u, 10u + i, 4096ull * i, 4096u, 16384u));
    }

    PageReadCoalesceSettings settings{};
    settings.maxGapBytes = 0u;
    settings.maxBatchBytes = 8192u;   // At most 2 pages per batch.
    settings.maxPagesPerBatch = 16u;

    gp::Vector<CoalescedPageRead> batches{};
    coalescePageReads(items, settings, batches);

    ASSERT_EQ(batches.size(), 3u);
    UInt32 totalItems = 0u;
    for (const CoalescedPageRead& batch: batches)
    {
        EXPECT_LE(batch.totalBytes, settings.maxBatchBytes);
        totalItems += batch.itemCount;
    }
    EXPECT_EQ(totalItems, 5u);

    // Also verify maxPagesPerBatch cap.
    settings.maxBatchBytes = 1024u * 1024u;
    settings.maxPagesPerBatch = 2u;
    coalescePageReads(items, settings, batches);
    ASSERT_EQ(batches.size(), 3u);
    for (const CoalescedPageRead& batch: batches)
    {
        EXPECT_LE(batch.itemCount, 2u);
    }
}

}   // namespace gp::renderer::tests
