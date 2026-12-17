// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "memory/allocators/OffsetAllocator.hpp"
#include "containers/arrays/Vector.hpp"
#include <gtest/gtest.h>
#include <iterator>   // IWYU pragma: keep
#include <random>

namespace gp::memory::tests
{

namespace
{

// Power-of-two sizes are exactly representable by the allocator's bins, so the whole range is allocatable.
constexpr UInt32 kRangeSize = 1024u;
constexpr UInt32 kMaxAllocations = 256u;

/// @brief Returns the largest gap between live allocations of a reference model.
/// @brief One live allocation of the randomized test, kept sorted by offset.
struct LiveRange
{
    UInt32 offset{ 0u };
    UInt32 size{ 0u };
};

/// @brief Orders live ranges by offset (for `gp::Vector::lowerBound`).
[[nodiscard]] bool isOffsetLess(const LiveRange& lhs, const LiveRange& rhs) noexcept
{
    return lhs.offset < rhs.offset;
}

/// @brief Returns the index of the first live range at or after `offset`.
[[nodiscard]] USize findRange(const gp::Vector<LiveRange>& liveRanges, const UInt32 offset) noexcept
{
    return liveRanges.lowerBound(LiveRange{ offset, 0u }, &isOffsetLess);
}

UInt32 largestGap(const gp::Vector<LiveRange>& liveRanges, const UInt32 rangeSize)
{
    UInt32 largest = 0u;
    UInt32 cursor = 0u;
    for (const LiveRange& range: liveRanges)
    {
        largest = range.offset - cursor > largest ? range.offset - cursor : largest;
        cursor = range.offset + range.size;
    }
    return rangeSize - cursor > largest ? rangeSize - cursor : largest;
}

}   // namespace

TEST(OffsetAllocatorTest, FreshAllocatorReportsWholeRangeFree)
{
    const OffsetAllocator allocator(kRangeSize, kMaxAllocations);
    const OffsetAllocatorStorageReport report = allocator.storageReport();

    EXPECT_EQ(allocator.getSize(), kRangeSize);
    EXPECT_EQ(report.totalFreeSpace, kRangeSize);
    EXPECT_EQ(report.largestFreeRegion, kRangeSize);
}

TEST(OffsetAllocatorTest, SequentialAllocationsArePacked)
{
    OffsetAllocator allocator(kRangeSize, kMaxAllocations);

    const OffsetAllocation first = allocator.allocate(100u);
    const OffsetAllocation second = allocator.allocate(28u);
    const OffsetAllocation third = allocator.allocate(1u);

    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());
    ASSERT_TRUE(third.isValid());
    EXPECT_EQ(first.offset, 0u);
    EXPECT_EQ(second.offset, 100u);
    EXPECT_EQ(third.offset, 128u);
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, kRangeSize - 129u);
}

TEST(OffsetAllocatorTest, ZeroSizeAndInvalidFreeAreRejected)
{
    OffsetAllocator allocator(kRangeSize, kMaxAllocations);

    EXPECT_FALSE(allocator.allocate(0u).isValid());

    allocator.free(OffsetAllocation{});

    EXPECT_EQ(allocator.storageReport().totalFreeSpace, kRangeSize);
}

TEST(OffsetAllocatorTest, ExhaustionBySpace)
{
    OffsetAllocator allocator(kRangeSize, kMaxAllocations);

    const OffsetAllocation whole = allocator.allocate(kRangeSize);
    ASSERT_TRUE(whole.isValid());
    EXPECT_EQ(whole.offset, 0u);
    EXPECT_FALSE(allocator.allocate(1u).isValid());
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 0u);
    EXPECT_EQ(allocator.storageReport().largestFreeRegion, 0u);

    allocator.free(whole);

    EXPECT_TRUE(allocator.allocate(kRangeSize).isValid());
}

TEST(OffsetAllocatorTest, ExhaustionByNodeBudget)
{
    constexpr UInt32 kNodeBudget = 4u;
    OffsetAllocator allocator(kRangeSize, kNodeBudget);

    // Each split keeps one node for the free tail, so `budget - 1` allocations fit.
    gp::Vector<OffsetAllocation> allocations;
    for (UInt32 index = 0u; index < kNodeBudget - 1u; ++index)
    {
        allocations.pushBack(allocator.allocate(1u));
        ASSERT_TRUE(allocations.back().isValid());
    }
    EXPECT_FALSE(allocator.allocate(1u).isValid());
    EXPECT_EQ(allocator.storageReport().largestFreeRegion, 0u);

    allocator.free(allocations.back());

    EXPECT_TRUE(allocator.allocate(1u).isValid());
}

TEST(OffsetAllocatorTest, FragmentationLimitsLargestRegion)
{
    constexpr UInt32 kBlockSize = 64u;
    constexpr UInt32 kBlockCount = kRangeSize / kBlockSize;
    OffsetAllocator allocator(kRangeSize, kMaxAllocations);

    gp::Vector<OffsetAllocation> blocks;
    for (UInt32 index = 0u; index < kBlockCount; ++index)
    {
        blocks.pushBack(allocator.allocate(kBlockSize));
        ASSERT_TRUE(blocks.back().isValid());
    }
    for (UInt32 index = 0u; index < kBlockCount; index += 2u)
    {
        allocator.free(blocks[index]);
    }

    const OffsetAllocatorStorageReport report = allocator.storageReport();
    EXPECT_EQ(report.totalFreeSpace, kRangeSize / 2u);
    EXPECT_EQ(report.largestFreeRegion, kBlockSize);
    EXPECT_FALSE(allocator.allocate(kBlockSize * 2u).isValid());

    const OffsetAllocation refill = allocator.allocate(kBlockSize);
    ASSERT_TRUE(refill.isValid());
    EXPECT_EQ(refill.offset % (kBlockSize * 2u), 0u);
}

TEST(OffsetAllocatorTest, CoalescingRestoresWholeRangeInAnyFreeOrder)
{
    OffsetAllocator allocator(kRangeSize, kMaxAllocations);

    const OffsetAllocation left = allocator.allocate(256u);
    const OffsetAllocation middle = allocator.allocate(256u);
    const OffsetAllocation right = allocator.allocate(512u);
    ASSERT_TRUE(left.isValid());
    ASSERT_TRUE(middle.isValid());
    ASSERT_TRUE(right.isValid());

    // Free both ends first so the middle merges with a free neighbor on each side.
    allocator.free(left);
    allocator.free(right);
    EXPECT_EQ(allocator.storageReport().largestFreeRegion, 512u);
    allocator.free(middle);

    const OffsetAllocatorStorageReport report = allocator.storageReport();
    EXPECT_EQ(report.totalFreeSpace, kRangeSize);
    EXPECT_EQ(report.largestFreeRegion, kRangeSize);

    const OffsetAllocation whole = allocator.allocate(kRangeSize);
    ASSERT_TRUE(whole.isValid());
    EXPECT_EQ(whole.offset, 0u);
}

TEST(OffsetAllocatorTest, ResetReleasesEverything)
{
    OffsetAllocator allocator(kRangeSize, kMaxAllocations);
    for (UInt32 index = 0u; index < 10u; ++index)
    {
        ASSERT_TRUE(allocator.allocate(50u).isValid());
    }

    allocator.reset();

    EXPECT_EQ(allocator.storageReport().totalFreeSpace, kRangeSize);
    EXPECT_EQ(allocator.allocate(kRangeSize).offset, 0u);
}

TEST(OffsetAllocatorTest, RandomOperationsMatchReferenceModel)
{
    constexpr UInt32 kRandomRangeSize = 1u << 16u;
    constexpr UInt32 kOperationCount = 10000u;
    constexpr UInt32 kMaxRequestSize = 2048u;

    OffsetAllocator allocator(kRandomRangeSize, 4096u);
    std::mt19937 random(0x6A09E667u);
    gp::Vector<LiveRange> liveRanges;   // Sorted by offset.
    gp::Vector<OffsetAllocation> liveAllocations;
    UInt32 liveSize = 0u;
    UInt32 failedAllocations = 0u;

    for (UInt32 operation = 0u; operation < kOperationCount; ++operation)
    {
        const bool shouldAllocate = liveAllocations.isEmpty() || (random() % 100u) < 55u;
        if (shouldAllocate)
        {
            const UInt32 size = 1u + random() % kMaxRequestSize;
            const OffsetAllocation allocation = allocator.allocate(size);
            if (!allocation.isValid())
            {
                // Bin rounding costs at most ~25%, so a failure with a gap twice the request is a real bug.
                ++failedAllocations;
                ASSERT_LT(largestGap(liveRanges, kRandomRangeSize), size * 2u) << "operation " << operation;
                continue;
            }

            ASSERT_LE(allocation.offset + size, kRandomRangeSize);
            const USize next = findRange(liveRanges, allocation.offset);
            if (next < liveRanges.size())
            {
                ASSERT_GE(liveRanges[next].offset, allocation.offset + size) << "overlaps next range";
            }
            if (next > 0u)
            {
                const LiveRange& prev = liveRanges[next - 1u];
                ASSERT_LE(prev.offset + prev.size, allocation.offset) << "overlaps previous range";
            }

            liveRanges.insertAt(next, LiveRange{ allocation.offset, size });
            liveAllocations.pushBack(allocation);
            liveSize += size;
        }
        else
        {
            const UInt32 victim = random() % static_cast<UInt32>(liveAllocations.size());
            const OffsetAllocation allocation = liveAllocations[victim];
            liveAllocations[victim] = liveAllocations.back();
            liveAllocations.popBack();

            const USize index = findRange(liveRanges, allocation.offset);
            ASSERT_LT(index, liveRanges.size());
            liveSize -= liveRanges[index].size;
            liveRanges.removeAt(index);
            allocator.free(allocation);
        }

        ASSERT_EQ(allocator.storageReport().totalFreeSpace, kRandomRangeSize - liveSize);
    }

    // The sequence must have pushed the allocator into contention, or the failure check proved nothing.
    EXPECT_GT(failedAllocations, 0u);

    for (const OffsetAllocation& allocation: liveAllocations)
    {
        allocator.free(allocation);
    }

    const OffsetAllocatorStorageReport report = allocator.storageReport();
    EXPECT_EQ(report.totalFreeSpace, kRandomRangeSize);
    EXPECT_EQ(report.largestFreeRegion, kRandomRangeSize);
    EXPECT_EQ(allocator.allocate(kRandomRangeSize).offset, 0u);
}

TEST(OffsetAllocatorTest, AllocateAtPlacesTheExactRangeAndSplitsTheRegion)
{
    OffsetAllocator allocator(1024u, 16u);
    const OffsetAllocation middle = allocator.allocateAt(512u, 128u);
    ASSERT_TRUE(middle.isValid());
    EXPECT_EQ(middle.offset, 512u);
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 896u);

    // Head [0, 512) and tail [640, 1024) stay usable, including exact placement at their edges.
    const OffsetAllocation head = allocator.allocateAt(0u, 512u);
    const OffsetAllocation tail = allocator.allocateAt(640u, 384u);
    ASSERT_TRUE(head.isValid());
    ASSERT_TRUE(tail.isValid());
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 0u);
    EXPECT_FALSE(allocator.allocate(1u).isValid());

    // Freeing in any order coalesces through the relinked neighbors.
    allocator.free(middle);
    allocator.free(tail);
    allocator.free(head);
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 1024u);
    EXPECT_EQ(allocator.allocate(1024u).offset, 0u);
}

TEST(OffsetAllocatorTest, AllocateAtRejectsUsedOutOfRangeAndEmptyRequests)
{
    OffsetAllocator allocator(256u, 8u);
    const OffsetAllocation used = allocator.allocateAt(64u, 64u);
    ASSERT_TRUE(used.isValid());

    EXPECT_FALSE(allocator.allocateAt(100u, 8u).isValid());      // Inside the used range.
    EXPECT_FALSE(allocator.allocateAt(32u, 64u).isValid());      // Straddles free and used.
    EXPECT_FALSE(allocator.allocateAt(250u, 16u).isValid());     // Past the end.
    EXPECT_FALSE(allocator.allocateAt(0u, 0u).isValid());
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 192u);   // Failures leave the allocator unchanged.
}

TEST(OffsetAllocatorTest, AllocateAtFailsCleanlyWhenTheNodeBudgetIsShort)
{
    OffsetAllocator allocator(128u, 2u);                           // Two nodes: one free region + one spare.
    EXPECT_FALSE(allocator.allocateAt(16u, 16u).isValid());        // Needs head, used and tail.
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 128u);
    const OffsetAllocation edge = allocator.allocateAt(0u, 16u);   // Used + tail fits.
    ASSERT_TRUE(edge.isValid());
    allocator.free(edge);
    EXPECT_EQ(allocator.allocate(128u).offset, 0u);
}

TEST(OffsetAllocatorTest, AllocateAtCompactsALiveLayoutLeft)
{
    // Free + allocateAt is how a compaction moves an allocation into the hole on its left, even when they overlap.
    OffsetAllocator allocator(64u, 16u);
    const OffsetAllocation a = allocator.allocate(8u);
    OffsetAllocation b = allocator.allocate(16u);
    allocator.free(a);
    allocator.free(b);
    b = allocator.allocateAt(8u, 16u);
    ASSERT_TRUE(b.isValid());
    allocator.free(b);
    const OffsetAllocation moved = allocator.allocateAt(0u, 16u);   // Overlaps its old range [8, 24).
    ASSERT_TRUE(moved.isValid());
    EXPECT_EQ(allocator.storageReport().totalFreeSpace, 48u);
    EXPECT_EQ(allocator.allocate(48u).offset, 16u);
}

}   // namespace gp::memory::tests
