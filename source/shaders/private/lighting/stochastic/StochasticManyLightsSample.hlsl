// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.5 Stochastic Many-Lights Pass 1: Fixed-Budget RIS / ReSTIR Light Candidate Sampling.
// Evaluates a fixed number of candidates per pixel regardless of total scene light count (1,000+),
// emitting `kSamplesPerPixel` weighted light samples into `gLightSamples`.

#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/stochastic/StochasticLightingCommon.hlsli"

#define GP_STOCHASTIC_LIGHTS_SPP 2u

struct StochasticLightSampleGpu
{
    uint lightIndex;
    float weight;
    float visibility;
    float lightDistance;
};

float4x4 uViewProj;
float4x4 uInvViewProj;
float4 uCameraPosAndPad;
uint4 uDimsAndLights;   // xy = width/height, z = lightCount, w = frameIndex
uint4 uRisParams;       // x = candidateCount, y = samplesPerPixel, z = traceSteps, w = tlasIndex
uint4 uTileParams;      // x = stochasticTileCountX (0=off), y = stochasticTileCountY, zw = reserved

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;
[[vk::binding(3)]] Texture2D<float4> gGBufferB;
[[vk::binding(4)]] Texture2D<float4> gGBufferC;
[[vk::binding(5)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(6)]] RWStructuredBuffer<StochasticLightSampleGpu> gLightSamples;
[[vk::binding(7)]] StructuredBuffer<uint> gStochasticTileBitmask;

uint pcgHash(inout uint state)
{
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand01(inout uint state)
{
    return float(pcgHash(state) & 0x00FFFFFFu) / 16777216.0f;
}

[numthreads(8, 8, 1)]
void sampleLightsCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uDimsAndLights.x || pixel.y >= uDimsAndLights.y)
    {
        return;
    }

    const uint pixelIndex = pixel.y * uDimsAndLights.x + pixel.x;
    const uint baseSlot = pixelIndex * GP_STOCHASTIC_LIGHTS_SPP;

    // P5.8: Skip empty/sky 8x8 tiles classified by the shared stochastic lighting front-end.
    bool tileCulled = false;
    if (uTileParams.x > 0u && uTileParams.y > 0u)
    {
        const uint tx = min(pixel.x >> 3u, uTileParams.x - 1u);
        const uint ty = min(pixel.y >> 3u, uTileParams.y - 1u);
        tileCulled = (gStochasticTileBitmask[ty * uTileParams.x + tx] & GP_STOCHASTIC_TILE_NEEDS_MANY_LIGHTS) == 0u;
    }

    const float depth = tileCulled ? 0.0f : gSceneDepth.Load(int3(pixel, 0));
    const uint lightCount = uDimsAndLights.z;

    if (tileCulled || depth <= 1e-6f || lightCount == 0u)
    {
        [unroll]
        for (uint s = 0u; s < GP_STOCHASTIC_LIGHTS_SPP; ++s)
        {
            StochasticLightSampleGpu emptySample;
            emptySample.lightIndex = 0xFFFFFFFFu;
            emptySample.weight = 0.0f;
            emptySample.visibility = 0.0f;
            emptySample.lightDistance = 0.0f;
            gLightSamples[baseSlot + s] = emptySample;
        }
        return;
    }

    const float3 encodedAlbedo = gGBufferA.Load(int3(pixel, 0)).rgb;
    const float3 albedo = encodedAlbedo * encodedAlbedo;
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const float2 mr = gGBufferC.Load(int3(pixel, 0)).xy;
    const float3 worldPos = reconstructWorldPosition(pixel, float2(uDimsAndLights.xy), depth, uInvViewProj);
    const float3 V = normalize(uCameraPosAndPad.xyz - worldPos);

    uint rng = (pixel.x * 1973u + pixel.y * 9277u + uDimsAndLights.w * 26699u) | 1u;
    const uint candidatesPerSample = max(uRisParams.x / GP_STOCHASTIC_LIGHTS_SPP, 4u);
    const float sourcePdf = 1.0f / float(lightCount);

    [unroll]
    for (uint s = 0u; s < GP_STOCHASTIC_LIGHTS_SPP; ++s)
    {
        uint selectedLight = 0xFFFFFFFFu;
        float selectedTargetPdf = 0.0f;
        float selectedDist = 0.0f;
        float weightSum = 0.0f;

        for (uint c = 0u; c < candidatesPerSample; ++c)
        {
            const uint candIdx = min(uint(rand01(rng) * float(lightCount)), lightCount - 1u);
            const GpuLight light = gLights[candIdx];
            const LightRadiance lr = evaluateLightRadiance(light, worldPos);
            // RIS target only: a single-slab approximation of the layered stack the denoise pass shades with. Any
            // target positive wherever that stack is keeps the estimate unbiased; a closer one only lowers variance.
            const float3 contrib = evaluateBRDF(N, V, lr.L, albedo, mr.x, mr.y, lr.irradiance);
            const float targetPdf = dot(max(contrib, 0.0f), float3(0.2126f, 0.7152f, 0.0722f));
            const float risWeight = targetPdf / max(sourcePdf, 1e-7f);
            weightSum += risWeight;

            if (risWeight > 0.0f && rand01(rng) * weightSum < risWeight)
            {
                selectedLight = candIdx;
                selectedTargetPdf = targetPdf;
                selectedDist = (light.type == 0u) ? 64.0f : length(light.position - worldPos);
            }
        }

        StochasticLightSampleGpu outSample;
        outSample.lightIndex = selectedLight;
        outSample.weight = (selectedLight != 0xFFFFFFFFu && selectedTargetPdf > 1e-6f)
                               ? (weightSum / (float(candidatesPerSample) * selectedTargetPdf))
                               : 0.0f;
        outSample.visibility = 1.0f;
        outSample.lightDistance = selectedDist;
        gLightSamples[baseSlot + s] = outSample;
    }
}
