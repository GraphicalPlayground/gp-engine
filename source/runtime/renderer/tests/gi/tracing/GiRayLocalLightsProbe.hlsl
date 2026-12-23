// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `GiRayLights.tests.cpp`: draws one unshadowed light sample per thread at a fixed surface point with
// the shipped reservoir, and writes the irradiance it stands for.

#include "/Engine/Shaders/private/gi/tracing/GiRayLocalLights.hlsli"

// `$Globals` mirrors `GiRayLocalLightsProbeParams` (16 bytes).
uint uSampleCount;
uint uFirstLight;
uint uLightCount;
uint uPad;

[[vk::binding(1)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(2)]] RWStructuredBuffer<float4> gOutSamples;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= uSampleCount)
    {
        return;
    }
    uint rng = dispatchId.x * 73856093u;
    GiLightReservoir reservoir = makeGiLightReservoir();
    addGiLocalLightCandidates(
        reservoir, gLights, uFirstLight, uLightCount, float3(0.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), rng
    );
    gOutSamples[dispatchId.x] = float4(resolveGiLightReservoir(reservoir), 0.0f);
}
