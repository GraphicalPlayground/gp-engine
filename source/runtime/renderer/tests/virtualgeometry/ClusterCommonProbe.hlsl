// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `ClusterCommon.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0] uint4 (visibleClusterFlags, byteOffset, unused, unused); the whole case buffer doubles as the byte
//            stream `loadMeshletTriangleByte` reads.
//   results  [0] (getVisibleClusterLodLevel(flags), loadMeshletTriangleByte(gCases, byteOffset), unused, unused)

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const uint4 input = gCases.Load4(i * 16u);
    gResults[i] = float4(
        float(getVisibleClusterLodLevel(input.x)), float(loadMeshletTriangleByte(gCases, input.y)), 0.0f, 0.0f
    );
}
