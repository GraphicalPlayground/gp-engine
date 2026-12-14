// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Compute Visibility Buffer + Depth Export pass (P3.8):
//   Replaces the fullscreen graphics `VisBufferMerge` pass (`SV_Depth` output) with an 8x8 compute resolve that merges
//   the 64-bit SW rasterizer output (`gSwVisBuffer64`) against hardware `SceneDepth` (`gHwSceneDepth`) using Reverse-Z
//   `>=` (`DepthNearOrEqual`), updates `gVisibilityBuffer` (`R32_UInt` UAV) in-place, and writes tightly packed
//   `R32_Float` depths to `gExportedDepth` for hardware DMA copy (`copyBufferToTexture`) into `SceneDepth` (`D32_Float`).
//   Translucency, decals, Hi-Z, SSAO, and Pass 2 occlusion all read/depth-test against the exported `SceneDepth`.

#define GP_VISBUFFER_ENABLE_INT64
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

uint4 uExportParams;   // x: target width, y: target height, zw: unused.

[[vk::binding(1)]] StructuredBuffer<uint64_t> gSwVisBuffer64;
[[vk::binding(2)]] Texture2D<float> gHwSceneDepth;
[[vk::binding(3)]] RWTexture2D<uint> gVisibilityBuffer;
[[vk::binding(4)]] RWStructuredBuffer<float> gExportedDepth;

[numthreads(8, 8, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint width = uExportParams.x;
    const uint height = uExportParams.y;
    if (dtid.x >= width || dtid.y >= height)
    {
        return;
    }

    const uint pixelIndex = dtid.y * width + dtid.x;
    const float hwDepth = gHwSceneDepth.Load(int3(int(dtid.x), int(dtid.y), 0));
    const uint64_t swWord = gSwVisBuffer64[pixelIndex];

    float resolvedDepth = hwDepth;
    if (swWord != uint64_t(0))
    {
        const float swDepth = asfloat(unpackVisBuffer64DepthBits(swWord));
        if (swDepth >= hwDepth)
        {
            resolvedDepth = swDepth;
            gVisibilityBuffer[dtid.xy] = unpackVisBuffer64Id(swWord);
        }
    }

    gExportedDepth[pixelIndex] = resolvedDepth;
}
