// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `SwRasterDispatch.tests.cpp`: thread `i` appends cluster `i` to a SW list through the shipped
// `appendSwRasterCluster`, exactly as the cull and traversal emitters do, so the test can raster the args it leaves.

#include "/Engine/Shaders/private/virtualgeometry/SwRasterArgs.hlsli"

// `$Globals`: x appends, y list capacity.
uint4 uProbeParams;

[[vk::binding(1)]] RWStructuredBuffer<uint> gSwRasterArgs;
[[vk::binding(2)]] RWStructuredBuffer<uint> gSwClusterIndices;

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uProbeParams.x)
    {
        return;
    }
    const uint slot = appendSwRasterCluster(gSwRasterArgs, 0u, uProbeParams.y);
    if (slot < uProbeParams.y)
    {
        gSwClusterIndices[slot] = dtid.x;
    }
}
