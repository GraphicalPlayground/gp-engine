// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/ClusterRayTracingLayouts.hpp"
#include "../support/GoldenBytes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsClusterRayTracingTest, StreamOutJobGoldenBytes)
{
    ClusterStreamOutJobGpu job{};
    job.clusterIndex = 0x00012345u;
    job.outIndexOffset = 0x00000300u;
    job.meshletVertexBase = 0x00040000u;
    job.meshletTriangleByteBase = 0x00100004u;
    job.positionBase = 0x00002000u;
    job.clusterId = 0x00000041u;
    job.geometryIndex = 0x00000002u;

    GoldenBytes()
        .u32(0x00012345u)
        .u32(0x00000300u)
        .u32(0x00040000u)
        .u32(0x00100004u)
        .u32(0x00002000u)
        .u32(0x00000041u)
        .u32(0x00000002u)
        .u32(0u)
        .expectMatches(job);
}

TEST(LayoutsClusterRayTracingTest, AuxRecordsPackClusterAndTriangle)
{
    static_assert(packClusterRayTracingAux(5u, 3u) == ((5u << 8u) | 3u));
    EXPECT_EQ(
        packClusterRayTracingAux(kClusterRayTracingAuxMaxCluster, 123u) >> kClusterRayTracingAuxTriangleBits,
        kClusterRayTracingAuxMaxCluster
    );
    EXPECT_EQ(packClusterRayTracingAux(7u, 0x1FFu) & 0xFFu, 0xFFu);
}

TEST(LayoutsClusterRayTracingTest, AuxSlotsAreUniquePerTriangleAcrossRanges)
{
    // Range [10, 16) then range [17, 23), both unaligned to 3: every triangle start maps to its own slot.
    EXPECT_EQ(getClusterRayTracingAuxSlot(10u), 3u);
    EXPECT_EQ(getClusterRayTracingAuxSlot(13u), 4u);
    EXPECT_EQ(getClusterRayTracingAuxSlot(17u), 5u);
    EXPECT_EQ(getClusterRayTracingAuxSlot(20u), 6u);
}

TEST(LayoutsClusterRayTracingTest, ConstantsMatchTheShaderMirror)
{
    // `ClusterRayTracingLayouts.hlsli` hard-codes the same values.
    EXPECT_EQ(kClusterStreamOutGroupSize, 128u);
    EXPECT_EQ(kClusterRayTracingAuxTriangleBits, 8u);
}

}   // namespace gp::rendercore::tests
