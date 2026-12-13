// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `RasterTriangle.tests.cpp`: rasterizes one triangle per thread with the shipped
// `RasterTriangle.hlsli` loops and counts every write, so a pixel written twice (or never) is visible on the CPU.

uint4 uParams;   // x: triangle count, y: target width, z: target height, w: 0 adaptive, 1 rect, 2 scanline.

[[vk::binding(1)]] StructuredBuffer<float4> gVertices;     // 3 per triangle: xy pixels, z depth; v0.w != 0 culls.
[[vk::binding(2)]] RWStructuredBuffer<uint> gOverdraw;     // Writes per pixel.
[[vk::binding(3)]] RWStructuredBuffer<uint> gDepthBits;    // Max `asuint(depth)` per pixel (depths are positive).
[[vk::binding(4)]] RWStructuredBuffer<uint> gScanlineChosen;   // Per triangle: 1 when its wave walked spans.

static const uint kRasterModeAdaptive = 0u;
static const uint kRasterModeRect = 1u;

/// `RasterTriangle.hlsli` callback: counts the write and keeps the depth.
void writeRasterTrianglePixel(uint2 pixel, float depth, uint payload)
{
    const uint index = pixel.y * uParams.y + pixel.x;
    InterlockedAdd(gOverdraw[index], 1u);
    InterlockedMax(gDepthBits[index], asuint(depth));
}

#include "/Engine/Shaders/private/virtualgeometry/raster/RasterTriangle.hlsli"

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
    const RasterTriangle tri = setupRasterTriangle(
        int4(0, 0, int(uParams.y), int(uParams.z)),
        snapToSubpixel(a.xy),
        snapToSubpixel(b.xy),
        snapToSubpixel(c.xy),
        float3(a.z, b.z, c.z),
        a.w != 0.0f
    );
    if (!tri.isValid)
    {
        gScanlineChosen[dtid.x] = 0u;
        return;
    }
    if (uParams.w == kRasterModeAdaptive)
    {
        gScanlineChosen[dtid.x] = shouldRasterizeTriangleScanline(tri) ? 1u : 0u;
        rasterizeTriangle(tri, 0u);
    }
    else
    {
        const bool useScanline = uParams.w != kRasterModeRect;
        gScanlineChosen[dtid.x] = useScanline ? 1u : 0u;
        rasterizeTriangleRows(tri, useScanline, 0u);
    }
}
