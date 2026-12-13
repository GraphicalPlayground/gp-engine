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

}   // namespace gp::rendercore::tests
