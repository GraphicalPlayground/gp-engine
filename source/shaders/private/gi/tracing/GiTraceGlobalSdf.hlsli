// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_TRACE_GLOBAL_SDF_HLSLI
#define GP_GI_TRACE_GLOBAL_SDF_HLSLI

#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"
#include "/Engine/Shaders/private/gi/tracing/GiTraceInterface.hlsli"

/// @brief Software Global SDF sphere-trace backend returning radiance from the surface cache.
GiTraceHit traceGiRayGlobalSdf(
    GiTraceRay ray,
    Clipmap3DLevelParams levels[GP_CLIPMAP_3D_MAX_LEVELS],
    uint levelCount,
    Texture3D<float> globalSdfVolume,
    SamplerState linearWrapSampler,
    uint maxSteps,
    StructuredBuffer<SurfaceCacheCardGpu> cards,
    uint cardCount,
    Texture2D<float4> finalLightingAtlas,
    SamplerState linearClampSampler,
    float3 skyRadiance
)
{
    GlobalSdfTraceResult trace = sphereTraceGlobalSdf(
        levels,
        levelCount,
        globalSdfVolume,
        linearWrapSampler,
        ray.origin,
        ray.direction,
        ray.tMin,
        ray.tMax,
        max(maxSteps, 16u)
    );

    if (!trace.hit)
    {
        return makeGiTraceMiss(ray, skyRadiance, trace.steps);
    }

    float3 cardNormal = trace.hitNormal;
    float3 radiance = evaluateSurfaceCacheHitAtWorldPos(
        trace.hitPos,
        trace.hitNormal,
        cards,
        cardCount,
        finalLightingAtlas,
        linearClampSampler,
        cardNormal
    );

    GiTraceHit hit;
    hit.hit = true;
    hit.hitT = trace.hitT;
    hit.hitPos = trace.hitPos;
    hit.hitNormal = cardNormal;
    hit.radiance = radiance;
    hit.steps = trace.steps;
    return hit;
}

#endif   // GP_GI_TRACE_GLOBAL_SDF_HLSLI
