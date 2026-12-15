// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.5 Stochastic Many-Lights Pass 2: Tiered Visibility Tracing (Screen Trace -> Far-Field Fallback).
// Traces a fixed `GP_STOCHASTIC_LIGHTS_SPP` shadow rays per pixel regardless of scene light count.

#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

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
float4 uCameraPosAndPad;   // w = max screen-space contact shadow distance
uint4 uDimsAndLights;      // xy = width/height, z = lightCount, w = frameIndex
uint4 uRisParams;          // z = max screen trace steps, w = tlasIndex (0xFFFFFFFF if none)
uint4 uTileParams;         // x = stochasticTileCountX (0=off), y = stochasticTileCountY, zw = reserved

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferB;
[[vk::binding(3)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(4)]] RWStructuredBuffer<StochasticLightSampleGpu> gLightSamples;
#if defined(GP_GI_ENABLE_HWRT)
[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);
#endif

[numthreads(8, 8, 1)]
void traceVisibilityCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uDimsAndLights.x || pixel.y >= uDimsAndLights.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 1e-6f)
    {
        return;
    }

    const float2 screenSize = float2(uDimsAndLights.xy);
    const float3 worldPos = reconstructWorldPosition(pixel, screenSize, depth, uInvViewProj);
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const uint baseSlot = (pixel.y * uDimsAndLights.x + pixel.x) * GP_STOCHASTIC_LIGHTS_SPP;
    const uint maxSteps = max(uRisParams.z, 8u);
    const float maxScreenDist = max(uCameraPosAndPad.w, 1.0f);

    [unroll]
    for (uint s = 0u; s < GP_STOCHASTIC_LIGHTS_SPP; ++s)
    {
        StochasticLightSampleGpu samp = gLightSamples[baseSlot + s];
        if (samp.lightIndex == 0xFFFFFFFFu || samp.lightIndex >= uDimsAndLights.z)
        {
            continue;
        }

        const GpuLight light = gLights[samp.lightIndex];
        const LightRadiance lr = evaluateLightRadiance(light, worldPos);
        const float traceDist = min(samp.lightDistance, maxScreenDist);
        const float3 rayStart = worldPos + N * 0.03f;

        float vis = 1.0f;
#if defined(GP_GI_ENABLE_HWRT)
        if (uRisParams.w != 0xFFFFFFFFu)
        {
            RayDesc shadowRay;
            shadowRay.Origin = rayStart;
            shadowRay.Direction = lr.L;
            shadowRay.TMin = 0.02f;
            shadowRay.TMax = max(samp.lightDistance - 0.05f, 0.03f);

            RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
            q.TraceRayInline(gTLAS[NonUniformResourceIndex(uRisParams.w)], RAY_FLAG_NONE, 0xFFu, shadowRay);
            q.Proceed();
            vis = (q.CommittedStatus() == COMMITTED_NOTHING) ? 1.0f : 0.0f;
        }
        else
#endif
        for (uint step = 1u; step <= maxSteps; ++step)
        {
            const float t = traceDist * (float(step) / float(maxSteps));
            const float3 p = rayStart + lr.L * t;
            const float4 clip = mul(uViewProj, float4(p, 1.0f));
            if (clip.w <= 1e-5f)
            {
                break;
            }
            const float3 ndc = clip.xyz / clip.w;
            const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            if (any(uv < 0.0f) || any(uv >= 1.0f))
            {
                break;
            }
            const int2 tapPx = clamp(int2(uv * screenSize), int2(0, 0), int2(uDimsAndLights.xy) - 1);
            const float sceneD = gSceneDepth.Load(int3(tapPx, 0));
            const float delta = sceneD - ndc.z;
            if (sceneD > 1e-6f && delta > 0.0f && delta < max(0.002f, sceneD * 0.04f))
            {
                vis = 0.0f;
                break;
            }
        }

        samp.visibility = vis;
        gLightSamples[baseSlot + s] = samp;
    }
}
