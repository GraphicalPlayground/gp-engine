// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Log2-Luminance Histogram (async compute).
// 16x16 threadgroups bin log2 luminance in shared memory before one atomic add per bin.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uParams;   // x: target width, y: target height, z: minLog2Lum, w: invLog2LumRange.
float4 uPreExposure;   // x: 1 / pre-exposure of the scene color, yzw: unused.

[[vk::binding(1)]] Texture2D<float4> gSceneColor;
[[vk::binding(2)]] RWStructuredBuffer<uint> gHistogram;

groupshared uint gs_bins[GP_HISTOGRAM_BIN_COUNT];

[numthreads(16, 16, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex)
{
    gs_bins[groupIndex] = 0u;
    GroupMemoryBarrierWithGroupSync();

    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(uParams.xy);
    if (all(pixel < targetSize))
    {
        const float3 color = gSceneColor.Load(int3(pixel, 0)).rgb;
        const float lum = computeLuminance(color) * uPreExposure.x;
        uint bin = 0u;
        if (lum >= exp2(uParams.z))
        {
            const float logLum = saturate((log2(lum) - uParams.z) * uParams.w);
            bin = clamp(uint(logLum * float(GP_HISTOGRAM_BIN_COUNT - 2u) + 1.0f), 1u, GP_HISTOGRAM_BIN_COUNT - 1u);
        }
        InterlockedAdd(gs_bins[bin], 1u);
    }

    GroupMemoryBarrierWithGroupSync();
    const uint count = gs_bins[groupIndex];
    if (count > 0u)
    {
        InterlockedAdd(gHistogram[groupIndex], count);
    }
}
