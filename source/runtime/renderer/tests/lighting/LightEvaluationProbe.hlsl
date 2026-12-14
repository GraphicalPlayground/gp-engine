// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `LightEvaluation.tests.cpp`: evaluates the shipped `evaluateLightRadiance` of light 0 at every
// sample position and writes `{irradiance, 0}` then `{L, 0}` per sample.

#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"

// `$Globals` mirrors `LightEvaluationProbeParams` (16 bytes).
uint uSampleCount;
uint3 uPad;

[[vk::binding(1)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(2)]] StructuredBuffer<float4> gPositions;
[[vk::binding(3)]] RWStructuredBuffer<float4> gOutSamples;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint sampleIndex = dispatchId.x;
    if (sampleIndex >= uSampleCount)
    {
        return;
    }
    const LightRadiance lightSample = evaluateLightRadiance(gLights[0], gPositions[sampleIndex].xyz);
    gOutSamples[sampleIndex * 2u] = float4(lightSample.irradiance, 0.0f);
    gOutSamples[sampleIndex * 2u + 1u] = float4(lightSample.L, 0.0f);
}
