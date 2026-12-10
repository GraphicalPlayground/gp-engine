// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagDispatchSchedule.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

static_assert(kClusterDagLevelsPerDispatch == 3u, "Must match kDagLevelsPerDispatch in ClusterDagQueue.hlsli.");
static_assert(kClusterDagTraverseDispatchCount == 4u, "12 BFS levels / 3 levels per dispatch.");
static_assert(getClusterDagDispatchCount(kClusterDagMaxBfsDepth) == kClusterDagTraverseDispatchCount);
static_assert(
    planClusterDagDispatch(0u, 4u, ClusterDagNodeList::Instances).output == ClusterDagNodeList::QueueA,
    "The plan must be usable in constant expressions."
);

TEST(ClusterDagDispatchScheduleTest, DispatchCountRoundsDepthUpToWholeDispatches)
{
    EXPECT_EQ(getClusterDagDispatchCount(0u), 0u);
    EXPECT_EQ(getClusterDagDispatchCount(1u), 1u);
    EXPECT_EQ(getClusterDagDispatchCount(3u), 1u);
    EXPECT_EQ(getClusterDagDispatchCount(4u), 2u);
    EXPECT_EQ(getClusterDagDispatchCount(12u), 4u);
    EXPECT_EQ(getClusterDagDispatchCount(13u), 5u);
}

TEST(ClusterDagDispatchScheduleTest, InstanceSourcePingPongsQueuesAndFlagsFirstAndLastDispatch)
{
    const ClusterDagNodeList expectedInputs[4]{ ClusterDagNodeList::Instances,
                                                ClusterDagNodeList::QueueA,
                                                ClusterDagNodeList::QueueB,
                                                ClusterDagNodeList::QueueA };
    const ClusterDagNodeList expectedOutputs[4]{
        ClusterDagNodeList::QueueA, ClusterDagNodeList::QueueB, ClusterDagNodeList::QueueA, ClusterDagNodeList::QueueB
    };
    const ClusterDagDispatchFlags expectedFlags[4]{ ClusterDagDispatchFlags::InstanceInput,
                                                    ClusterDagDispatchFlags::None,
                                                    ClusterDagDispatchFlags::None,
                                                    ClusterDagDispatchFlags::LastDispatch };
    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        const ClusterDagDispatchStep step = planClusterDagDispatch(i, 4u, ClusterDagNodeList::Instances);
        EXPECT_EQ(step.input, expectedInputs[i]) << "dispatch " << i;
        EXPECT_EQ(step.output, expectedOutputs[i]) << "dispatch " << i;
        EXPECT_EQ(step.flags, expectedFlags[i]) << "dispatch " << i;
    }
}

TEST(ClusterDagDispatchScheduleTest, OccludedSourceReadsOccludedListWithoutInstanceFlag)
{
    const ClusterDagDispatchStep first = planClusterDagDispatch(0u, 4u, ClusterDagNodeList::OccludedNodes);
    EXPECT_EQ(first.input, ClusterDagNodeList::OccludedNodes);
    EXPECT_EQ(first.output, ClusterDagNodeList::QueueA);
    EXPECT_EQ(first.flags, ClusterDagDispatchFlags::None);

    const ClusterDagDispatchStep second = planClusterDagDispatch(1u, 4u, ClusterDagNodeList::OccludedNodes);
    EXPECT_EQ(second.input, ClusterDagNodeList::QueueA);
    EXPECT_EQ(second.output, ClusterDagNodeList::QueueB);
}

TEST(ClusterDagDispatchScheduleTest, SingleDispatchIsBothInstanceInputAndLast)
{
    const ClusterDagDispatchStep step = planClusterDagDispatch(0u, 1u, ClusterDagNodeList::Instances);
    EXPECT_EQ(step.flags, ClusterDagDispatchFlags::InstanceInput | ClusterDagDispatchFlags::LastDispatch);
    EXPECT_EQ(static_cast<gp::UInt32>(step.flags), 3u);   // Bit values read by `traverseNodeCS`.
}

TEST(ClusterDagDispatchScheduleTest, OnlyPingPongListsAreQueues)
{
    EXPECT_TRUE(isClusterDagQueue(ClusterDagNodeList::QueueA));
    EXPECT_TRUE(isClusterDagQueue(ClusterDagNodeList::QueueB));
    EXPECT_FALSE(isClusterDagQueue(ClusterDagNodeList::Instances));
    EXPECT_FALSE(isClusterDagQueue(ClusterDagNodeList::OccludedNodes));
}

}   // namespace gp::renderer::tests
