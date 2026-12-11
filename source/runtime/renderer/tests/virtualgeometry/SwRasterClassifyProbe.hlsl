// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `SwRasterDispatch.tests.cpp`: runs the shipped `isClusterSwRasterCandidate` on one bounding sphere
// per thread and writes 1 when the cluster would be routed to the software rasterizer.

#include "/Engine/Shaders/private/virtualgeometry/SwRasterClassify.hlsli"

float4x4 uViewProj;
float4 uViewportSize;   // xy: render width/height in pixels.
uint4 uProbeParams;     // x: sphere count, y: triangles per cluster.

[[vk::binding(1)]] StructuredBuffer<float4> gSpheres;   // xyz: world center, w: radius.
[[vk::binding(2)]] RWStructuredBuffer<uint> gIsSwRaster;

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uProbeParams.x)
    {
        return;
    }
    const float4 sphere = gSpheres[dtid.x];
    gIsSwRaster[dtid.x] =
        isClusterSwRasterCandidate(uViewProj, uViewportSize.xy, sphere.xyz, sphere.w, uProbeParams.y, 0u) ? 1u : 0u;
}
