// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Auto-Exposure reduction & temporal eye adaptation (async compute, single 256-thread workgroup).
// Reads the 256-bin log2-luminance histogram, computes the weighted average luminance excluding bin 0 (near-black),
// derives target exposure, and exponentially adapts from last frame's extracted exposure buffer.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uParams0;   // x: minLog2Lum, y: log2LumRange, z: deltaTime * adaptSpeed, w: 1 if prev valid else 0.
float4 uParams1;   // x: minLuminance, y: maxLuminance, z: keyValue (0.18), w: unused.

[[vk::binding(1)]] StructuredBuffer<uint> gHistogram;
[[vk::binding(2)]] StructuredBuffer<float> gPrevExposure;
[[vk::binding(3)]] RWStructuredBuffer<float> gExposureOut;   // [0]: adapted luminance, [1]: exposure multiplier.

groupshared float gs_weightedSum[GP_HISTOGRAM_BIN_COUNT];
groupshared uint gs_pixelCount[GP_HISTOGRAM_BIN_COUNT];

[numthreads(GP_HISTOGRAM_BIN_COUNT, 1, 1)]
void mainCS(uint groupIndex : SV_GroupIndex)
{
    const uint count = gHistogram[groupIndex];
    // Bin 0 holds near-black pixels; exclude it from the average so dark borders do not blow out exposure.
    gs_weightedSum[groupIndex] = (groupIndex > 0u) ? float(count) * float(groupIndex) : 0.0f;
    gs_pixelCount[groupIndex] = (groupIndex > 0u) ? count : 0u;
    GroupMemoryBarrierWithGroupSync();

    [unroll]
    for (uint stride = uint(GP_HISTOGRAM_BIN_COUNT) >> 1u; stride > 0u; stride >>= 1u)
    {
        if (groupIndex < stride)
        {
            gs_weightedSum[groupIndex] += gs_weightedSum[groupIndex + stride];
            gs_pixelCount[groupIndex] += gs_pixelCount[groupIndex + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (groupIndex == 0u)
    {
        const float validPixels = max(float(gs_pixelCount[0]), 1.0f);
        const float weightedBin = gs_weightedSum[0] / validPixels;
        const float normalizedBin = saturate((weightedBin - 1.0f) / float(GP_HISTOGRAM_BIN_COUNT - 2u));
        const float avgLogLum = uParams0.x + normalizedBin * uParams0.y;
        const float targetLum = clamp(exp2(avgLogLum), max(uParams1.x, 0.001f), max(uParams1.y, 0.01f));

        float adaptedLum = targetLum;
        if (uParams0.w > 0.5f)
        {
            const float prevLum = clamp(gPrevExposure[0], max(uParams1.x, 0.001f), max(uParams1.y, 0.01f));
            const float adaptFactor = 1.0f - exp(-max(uParams0.z, 0.0f));
            adaptedLum = lerp(prevLum, targetLum, saturate(adaptFactor));
        }

        const float exposure = uParams1.z / max(adaptedLum, 0.001f);
        gExposureOut[0] = adaptedLum;
        gExposureOut[1] = clamp(exposure, 0.6f, 1.8f);
    }
}
