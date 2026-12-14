// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `RasterTriangle.tests.cpp`: runs the shipped `snapToSubpixel`, `setupRasterTriangle`,
// `evaluateRasterTriangleDepth` and `getRasterTriangleRowSpan` on one triangle per thread and writes every field.
//
// Per triangle, 8 `int4` results:
//   [0] snapped v0.xy, v1.xy      [1] snapped v2.xy, isValid, 0     [2] minPixel.xy, maxPixel.xy
//   [3] edgeAtMin, 0              [4] edgeStepX, 0                  [5] edgeStepY, 0
//   [6] asint(depthPlane), asint(depth at offset (1, 2))            [7] span of the first row, span of the last row

/// Unused here: the setup probe never rasterizes, but `RasterTriangle.hlsli` needs the callback declared.
void writeRasterTrianglePixel(uint2 pixel, float depth, uint payload)
{
}

#include "/Engine/Shaders/private/virtualgeometry/raster/RasterTriangle.hlsli"

uint4 uParams;   // x: triangle count, y: scissor width, z: scissor height, w: unused.

[[vk::binding(1)]] StructuredBuffer<float4> gVertices;   // 3 per triangle: xy pixels, z depth; v0.w != 0 culls.
[[vk::binding(2)]] RWStructuredBuffer<int4> gResults;

static const uint kResultsPerTriangle = 8u;

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uParams.x)
    {
        return;
    }
    const float4 a = gVertices[dtid.x * 3u + 0u];
    const float4 b = gVertices[dtid.x * 3u + 1u];
    const float4 c = gVertices[dtid.x * 3u + 2u];
    const int2 v0 = snapToSubpixel(a.xy);
    const int2 v1 = snapToSubpixel(b.xy);
    const int2 v2 = snapToSubpixel(c.xy);
    const RasterTriangle tri = setupRasterTriangle(
        int4(0, 0, int(uParams.y), int(uParams.z)), v0, v1, v2, float3(a.z, b.z, c.z), a.w != 0.0f
    );

    const int3 lastRowEdges = tri.edgeAtMin + (tri.maxPixel.y - tri.minPixel.y) * tri.edgeStepY;
    const uint base = dtid.x * kResultsPerTriangle;
    gResults[base + 0u] = int4(v0, v1);
    gResults[base + 1u] = int4(v2, tri.isValid ? 1 : 0, 0);
    gResults[base + 2u] = int4(tri.minPixel, tri.maxPixel);
    gResults[base + 3u] = int4(tri.edgeAtMin, 0);
    gResults[base + 4u] = int4(tri.edgeStepX, 0);
    gResults[base + 5u] = int4(tri.edgeStepY, 0);
    gResults[base + 6u] = int4(asint(tri.depthPlane), asint(evaluateRasterTriangleDepth(tri, int2(1, 2))));
    gResults[base + 7u] =
        int4(getRasterTriangleRowSpan(tri, tri.edgeAtMin), getRasterTriangleRowSpan(tri, lastRowEdges));
}
