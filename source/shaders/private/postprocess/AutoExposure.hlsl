// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Auto-Exposure reduction & temporal eye adaptation (async compute, single 256-thread workgroup).
// Reads the 256-bin log2-luminance histogram, computes the weighted average luminance excluding bin 0 (near-black),
// turns it into an exposure value (EV100), and exponentially adapts from last frame's extracted exposure buffer. The
// adaptation runs in stops, so dark-to-bright and bright-to-dark take the same time.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uParams0;   // x: minLog2Lum, y: log2LumRange, z: deltaTime * adaptSpeed, w: 1 if prev valid else 0.
float4 uParams1;   // x: lowest EV100, y: highest EV100, z: linear exposure bias, w: this frame's pre-exposure.
float4 uParams2;   // x: fixed EV100, y: 1 to use it, 0 to meter the scene, zw: unused.

[[vk::binding(1)]] StructuredBuffer<uint> gHistogram;
[[vk::binding(2)]] StructuredBuffer<float> gPrevExposure;
[[vk::binding(3)]] RWStructuredBuffer<float> gExposureOut;   // `ExposureData` of `CameraExposure.hpp`.

// Metering: the average luminance lands on 18% gray, so `2^EV100 = L / (0.18 * 1.2)`.
static const float kMeteredLuminanceAtEV0 = 0.18f * 1.2f;

// Eyes see a night street darker than a noon one: below this level the picture darkens by a share of every stop.
static const float kFullBrightnessEV100 = 12.0f;
static const float kDarkeningPerStop = 0.15f;
static const float kMaxDarkening = 2.5f;

/// Exposure the metered level asks for, in stops: darker scenes stay darker on screen.
float keepNightDark(float meteredEV100)
{
    return meteredEV100 + clamp((kFullBrightnessEV100 - meteredEV100) * kDarkeningPerStop, 0.0f, kMaxDarkening);
}

float exposureScaleFromEV100(float ev100)
{
    return 1.0f / (1.2f * exp2(ev100));
}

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
        const bool isFixed = uParams2.y > 0.5f;
        float ev100 = isFixed ? uParams2.x : clamp(keepNightDark(avgLogLum - log2(kMeteredLuminanceAtEV0)), uParams1.x, uParams1.y);
        // A frame without one lit pixel says nothing about the light: keep the last exposure.
        if (!isFixed && uParams0.w > 0.5f)
        {
            const float prevEV100 = clamp(gPrevExposure[0], uParams1.x, uParams1.y);
            const float adaptFactor = (gs_pixelCount[0] > 0u) ? 1.0f - exp(-max(uParams0.z, 0.0f)) : 0.0f;
            ev100 = lerp(prevEV100, ev100, saturate(adaptFactor));
        }

        gExposureOut[0] = ev100;
        gExposureOut[1] = exposureScaleFromEV100(ev100) * uParams1.z;
        gExposureOut[2] = uParams1.w;
        gExposureOut[3] = 1.0f / uParams1.w;
    }
}
