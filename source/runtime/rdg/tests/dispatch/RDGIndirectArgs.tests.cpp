// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "dispatch/RDGIndirectArgs.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

static_assert(kDispatchIndirectArgsBytes == 12u);
static_assert(makeDispatchIndirectArgs1D(65536u, 1u).threadGroupCountY == 2u);

TEST(RDGIndirectArgsTest, EmptyWorkloadBuildsAnEmptyRecord)
{
    const rhi::command::DispatchIndirectParameters args = makeDispatchIndirectArgs1D(0u, 64u);

    EXPECT_EQ(args.threadGroupCountX, 0u);
    EXPECT_EQ(args.threadGroupCountY, 1u);
    EXPECT_EQ(args.threadGroupCountZ, 1u);
}

TEST(RDGIndirectArgsTest, RecordMatchesTheWrappedGroupGrid)
{
    const gp::UInt32 threadCounts[] = { 1u, 65535u, 65536u, 10000000u };
    for (const gp::UInt32 threadCount: threadCounts)
    {
        const RDGGroupCount grid = computeGroupCountWrapped(threadCount, 64u);
        const rhi::command::DispatchIndirectParameters args = makeDispatchIndirectArgs1D(threadCount, 64u);

        EXPECT_EQ(args.threadGroupCountX, grid.x) << threadCount;
        EXPECT_EQ(args.threadGroupCountY, grid.y) << threadCount;
        EXPECT_EQ(args.threadGroupCountZ, grid.z) << threadCount;
    }
}

}   // namespace gp::rdg::tests
