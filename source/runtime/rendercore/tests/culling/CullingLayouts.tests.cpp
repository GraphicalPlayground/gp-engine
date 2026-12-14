// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/GoldenBytes.hpp"
#include "culling/CullingTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsClusterDagTest, InstanceRecordGoldenBytes)
{
    ClusterDagInstanceRecord record{};
    record.instanceIndex = 12u;
    record.rootNodeIndex = 300u;
    record.materialIndex = 4u;
    record.reserved = 3u;   // Three mesh sections.

    GoldenBytes().u32(12u).u32(300u).u32(4u).u32(3u).expectMatches(record);
}

TEST(LayoutsClusterDagTest, QueueItemGoldenBytes)
{
    GoldenBytes().u32(9u).u32(0x00ABCDEFu).u32(4u).expectMatches(ClusterDagQueueItem{ 9u, 0x00ABCDEFu, 4u });
}

TEST(LayoutsClusterDagTest, OccludedClusterGoldenBytes)
{
    GoldenBytes()
        .u32(7u)
        .u32(0x00012345u)
        .u32(2u)
        .u32(0x00000103u)
        .expectMatches(ClusterDagOccludedCluster{ 7u, 0x00012345u, 2u, 0x00000103u });
}

}   // namespace gp::rendercore::tests
