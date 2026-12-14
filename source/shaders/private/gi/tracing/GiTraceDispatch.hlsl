// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Unified GI ray-tracing dispatch shader compiling one backend per entry define:
//   - GP_GI_TRACE_ENTRY_HZB        (SM 6.0): screen-space HZB trace -> surface cache
//   - GP_GI_TRACE_ENTRY_GLOBAL_SDF (SM 6.0): software Global SDF trace -> surface cache
//   - GP_GI_TRACE_ENTRY_HWRT       (SM 6.5): hardware inline RayQuery -> surface cache

#include "/Engine/Shaders/private/gi/tracing/GiTraceInterface.hlsli"

#if defined(GP_GI_TRACE_ENTRY_HZB)

#include "/Engine/Shaders/private/gi/tracing/GiTraceHzb.hlsli"

uint4 gTraceCounts;          ///< x = rayCount, y = cardCount, zw = reserved.
float4 gSkyRadiance;         ///< rgb = sky radiance on miss, w = unused.
GiHzbTraceParams gHzbParams;

[[vk::binding(1, 0)]] StructuredBuffer<GiTraceRayGpu> gRays;
[[vk::binding(2, 0)]] StructuredBuffer<SurfaceCacheCardGpu> gCards;
[[vk::binding(3, 0)]] Texture2D<float4> gFinalLightingAtlas;
[[vk::binding(4, 0)]] Texture2D<float> gClosestHzb;
[[vk::binding(5, 0)]] SamplerState gLinearClampSampler;
[[vk::binding(6, 0)]] RWStructuredBuffer<GiTraceOutputGpu> gOutResults;

[numthreads(64, 1, 1)]
void traceHzbCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint rayIdx = dispatchThreadId.x;
    if (rayIdx >= gTraceCounts.x)
    {
        return;
    }

    GiTraceRay ray = unpackGiTraceRay(gRays[rayIdx]);
    GiTraceHit hit = traceGiRayHzb(
        ray,
        gHzbParams,
        gClosestHzb,
        gCards,
        gTraceCounts.y,
        gFinalLightingAtlas,
        gLinearClampSampler,
        gSkyRadiance.rgb
    );
    gOutResults[rayIdx] = packGiTraceOutput(hit);
}

#elif defined(GP_GI_TRACE_ENTRY_GLOBAL_SDF)

#include "/Engine/Shaders/private/gi/tracing/GiTraceGlobalSdf.hlsli"

uint4 gTraceCounts;   ///< x = rayCount, y = cardCount, z = sdfLevelCount, w = maxSteps.
float4 gSkyRadiance;  ///< rgb = sky radiance on miss, w = unused.
Clipmap3DLevelParams gLevels[GP_CLIPMAP_3D_MAX_LEVELS];

[[vk::binding(1, 0)]] StructuredBuffer<GiTraceRayGpu> gRays;
[[vk::binding(2, 0)]] StructuredBuffer<SurfaceCacheCardGpu> gCards;
[[vk::binding(3, 0)]] Texture2D<float4> gFinalLightingAtlas;
[[vk::binding(4, 0)]] Texture3D<float> gGlobalSdfVolume;
[[vk::binding(5, 0)]] SamplerState gLinearWrapSampler;
[[vk::binding(6, 0)]] SamplerState gLinearClampSampler;
[[vk::binding(7, 0)]] RWStructuredBuffer<GiTraceOutputGpu> gOutResults;

[numthreads(64, 1, 1)]
void traceGlobalSdfCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint rayIdx = dispatchThreadId.x;
    if (rayIdx >= gTraceCounts.x)
    {
        return;
    }

    GiTraceRay ray = unpackGiTraceRay(gRays[rayIdx]);
    GiTraceHit hit = traceGiRayGlobalSdf(
        ray,
        gLevels,
        gTraceCounts.z,
        gGlobalSdfVolume,
        gLinearWrapSampler,
        gTraceCounts.w,
        gCards,
        gTraceCounts.y,
        gFinalLightingAtlas,
        gLinearClampSampler,
        gSkyRadiance.rgb
    );
    gOutResults[rayIdx] = packGiTraceOutput(hit);
}

#elif defined(GP_GI_TRACE_ENTRY_HWRT)

#include "/Engine/Shaders/private/gi/tracing/GiTraceHwrt.hlsli"

uint4 gTraceCounts;   ///< x = rayCount, y = cardCount, z = tlasBindlessIndex, w = reserved.
float4 gSkyRadiance;  ///< rgb = sky radiance on miss, w = unused.

[[vk::binding(1, 0)]] StructuredBuffer<GiTraceRayGpu> gRays;
[[vk::binding(2, 0)]] StructuredBuffer<SurfaceCacheCardGpu> gCards;
[[vk::binding(3, 0)]] Texture2D<float4> gFinalLightingAtlas;
[[vk::binding(4, 0)]] SamplerState gLinearClampSampler;
[[vk::binding(5, 0)]] RWStructuredBuffer<GiTraceOutputGpu> gOutResults;

[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[];

[numthreads(64, 1, 1)]
void traceHwrtCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint rayIdx = dispatchThreadId.x;
    if (rayIdx >= gTraceCounts.x)
    {
        return;
    }

    GiTraceRay ray = unpackGiTraceRay(gRays[rayIdx]);
    GiTraceHit hit = traceGiRayHwrt(
        ray,
        gTLAS[NonUniformResourceIndex(gTraceCounts.z)],
        gCards,
        gTraceCounts.y,
        gFinalLightingAtlas,
        gLinearClampSampler,
        gSkyRadiance.rgb
    );
    gOutResults[rayIdx] = packGiTraceOutput(hit);
}

#endif
