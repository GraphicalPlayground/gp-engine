// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "dispatch/RDGGroupCount.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

constexpr gp::UInt32 kMaxUInt32 = 0xFFFFFFFFu;

/// @brief Builds a `{ x, y, 1 }` grid (a function keeps braces out of the gtest macro arguments).
[[nodiscard]] constexpr RDGGroupCount makeGrid(const gp::UInt32 x, const gp::UInt32 y) noexcept
{
    RDGGroupCount grid{};
    grid.x = x;
    grid.y = y;
    return grid;
}

/// @brief Walks the whole wrapped grid of a workload and checks every real group index is produced exactly once.
/// @param[in] threadCount Threads of the workload.
/// @param[in] groupSize Threads per group.
/// @return True when the grid covers `[0, groups)` with no index repeated.
[[nodiscard]] bool doesGridCoverEveryGroupOnce(const gp::UInt32 threadCount, const gp::UInt32 groupSize) noexcept
{
    const gp::UInt32 groupCount = computeGroupCount(threadCount, groupSize);
    const RDGGroupCount grid = computeGroupCountWrapped(threadCount, groupSize);
    gp::Vector<gp::UInt8> hits{};
    hits.resize(groupCount, 0u);
    gp::UInt32 realGroups = 0u;
    for (gp::UInt32 groupY = 0u; groupY < grid.y; ++groupY)
    {
        for (gp::UInt32 groupX = 0u; groupX < grid.x; ++groupX)
        {
            const gp::UInt32 index = getWrappedGroupIndex(groupX, groupY);
            if (index >= groupCount)
            {
                continue;   // padding group: the shader returns early
            }
            if (hits[index] != 0u)
            {
                return false;
            }
            hits[index] = 1u;
            ++realGroups;
        }
    }
    return realGroups == groupCount;
}

}   // namespace

static_assert(kMaxDispatchGroupsPerDimension == 65535u);
static_assert(computeGroupCount(0u, 64u) == 0u);
static_assert(computeGroupCount(1u, 64u) == 1u);
static_assert(computeGroupCount(64u, 64u) == 1u);
static_assert(computeGroupCount(65u, 64u) == 2u);
static_assert(computeGroupCount(kMaxUInt32, 1u) == kMaxUInt32);
static_assert(computeGroupCount(kMaxUInt32, 2u) == 2147483648u, "Ceil division must not overflow near UInt32 max.");
static_assert(computeGroupCount(100u, 0u) == 0u);
static_assert(computeGroupCountWrapped(65536u, 1u) == makeGrid(65535u, 2u));
static_assert(getWrappedGroupIndex(0u, 1u) == 65535u);

TEST(RDGGroupCountTest, DefaultGridIsAnEmptyDispatch)
{
    const RDGGroupCount grid{};

    EXPECT_EQ(grid.x, 0u);
    EXPECT_EQ(grid.y, 1u);
    EXPECT_EQ(grid.z, 1u);
}

TEST(RDGGroupCountTest, EqualityComparesAllThreeCounts)
{
    const RDGGroupCount grid{ 4u, 5u, 6u };

    EXPECT_TRUE(grid == RDGGroupCount(4u, 5u, 6u));
    EXPECT_FALSE(grid == RDGGroupCount(0u, 5u, 6u));
    EXPECT_FALSE(grid == RDGGroupCount(4u, 0u, 6u));
    EXPECT_FALSE(grid == RDGGroupCount(4u, 5u, 0u));
}

TEST(RDGGroupCountTest, ComputeGroupCountRoundsUpAndRejectsZeroGroupSize)
{
    EXPECT_EQ(computeGroupCount(0u, 64u), 0u);
    EXPECT_EQ(computeGroupCount(1u, 64u), 1u);
    EXPECT_EQ(computeGroupCount(128u, 64u), 2u);
    EXPECT_EQ(computeGroupCount(129u, 64u), 3u);
    EXPECT_EQ(computeGroupCount(kMaxUInt32, 64u), 67108864u);
    EXPECT_EQ(computeGroupCount(64u, 0u), 0u);
}

TEST(RDGGroupCountTest, WrappedGridMatchesExpectedShapes)
{
    EXPECT_EQ(computeGroupCountWrapped(0u, 64u), makeGrid(0u, 1u));
    EXPECT_EQ(computeGroupCountWrapped(1u, 1u), makeGrid(1u, 1u));
    EXPECT_EQ(computeGroupCountWrapped(65535u, 1u), makeGrid(65535u, 1u));
    EXPECT_EQ(computeGroupCountWrapped(65536u, 1u), makeGrid(65535u, 2u));
    EXPECT_EQ(computeGroupCountWrapped(10000000u, 1u), makeGrid(65535u, 153u));
    EXPECT_EQ(computeGroupCountWrapped(10000000u, 64u), makeGrid(65535u, 3u));
    EXPECT_EQ(computeGroupCountWrapped(65535u * 64u, 64u), makeGrid(65535u, 1u));
    EXPECT_EQ(computeGroupCountWrapped(65535u * 64u + 1u, 64u), makeGrid(65535u, 2u));
}

TEST(RDGGroupCountTest, WrappedGridStaysWithinDispatchLimitsWithMinimalPadding)
{
    // `kMaxUInt32` threads in groups of 1 exceed the 65535^2-group grid limit, so the sweep starts at group size 2.
    const gp::UInt32 threadCounts[] = { 1u, 65535u, 65536u, 10000000u, kMaxUInt32 };
    const gp::UInt32 groupSizes[] = { 2u, 64u, 256u };
    for (const gp::UInt32 threadCount: threadCounts)
    {
        for (const gp::UInt32 groupSize: groupSizes)
        {
            const gp::UInt64 groupCount = computeGroupCount(threadCount, groupSize);
            const RDGGroupCount grid = computeGroupCountWrapped(threadCount, groupSize);
            const gp::UInt64 gridGroups = static_cast<gp::UInt64>(grid.x) * grid.y;

            EXPECT_LE(grid.x, kMaxDispatchGroupsPerDimension) << threadCount << " / " << groupSize;
            EXPECT_LE(grid.y, kMaxDispatchGroupsPerDimension) << threadCount << " / " << groupSize;
            EXPECT_EQ(grid.z, 1u);
            EXPECT_GE(gridGroups, groupCount) << threadCount << " / " << groupSize;
            // One row fewer would not cover the workload: the padding is below one row.
            EXPECT_LT(gridGroups - groupCount, static_cast<gp::UInt64>(grid.x)) << threadCount << " / " << groupSize;
        }
    }
}

TEST(RDGGroupCountTest, WrappedGroupIndexCoversEveryGroupExactlyOnce)
{
    EXPECT_TRUE(doesGridCoverEveryGroupOnce(0u, 64u));
    EXPECT_TRUE(doesGridCoverEveryGroupOnce(1u, 1u));
    EXPECT_TRUE(doesGridCoverEveryGroupOnce(65535u, 1u));
    EXPECT_TRUE(doesGridCoverEveryGroupOnce(65536u, 1u));
    EXPECT_TRUE(doesGridCoverEveryGroupOnce(10000000u, 1u));
    EXPECT_TRUE(doesGridCoverEveryGroupOnce(10000000u, 64u));
}

TEST(RDGGroupCountTest, WrappedGroupIndexIsRowMajorOverMaxWidthRows)
{
    EXPECT_EQ(getWrappedGroupIndex(0u, 0u), 0u);
    EXPECT_EQ(getWrappedGroupIndex(65534u, 0u), 65534u);
    EXPECT_EQ(getWrappedGroupIndex(0u, 1u), 65535u);
    EXPECT_EQ(getWrappedGroupIndex(7u, 152u), 152u * 65535u + 7u);
}

}   // namespace gp::rdg::tests
