// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `GpuMatrixPacking.tests.cpp`: applies an uploaded `float4x4` (`mul(M, v)`, `-Zpc`) and an uploaded
// `PackedTransform3x4` (`transformPoint`) to every sample point, exactly as the scene vertex stages do, and writes
// `{M * (p, 1)}` then `{transformPoint(T, p), 0}` per sample.

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

// `$Globals` mirrors `GpuMatrixPackingProbeParams` (80 bytes).
float4x4 uMatrix;
uint uSampleCount;
uint3 uPad;

[[vk::binding(1)]] StructuredBuffer<PackedTransform3x4> gTransforms;
[[vk::binding(2)]] StructuredBuffer<float4> gPoints;
[[vk::binding(3)]] RWStructuredBuffer<float4> gOutSamples;

[numthreads(1, 1, 1)]
void mainCS()
{
    for (uint sampleIndex = 0u; sampleIndex < uSampleCount; ++sampleIndex)
    {
        const float3 p = gPoints[sampleIndex].xyz;
        gOutSamples[sampleIndex * 2u] = mul(uMatrix, float4(p, 1.0f));
        gOutSamples[sampleIndex * 2u + 1u] = float4(transformPoint(gTransforms[0], p), 0.0f);
    }
}
