// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_TRACE_HWRT_HLSLI
#define GP_GI_TRACE_HWRT_HLSLI

#include "/Engine/Shaders/private/gi/tracing/GiTraceInterface.hlsli"

/// @brief Hardware inline `RayQuery` backend hitting the TLAS and returning radiance from the surface cache.
GiTraceHit traceGiRayHwrt(
    GiTraceRay ray,
    RaytracingAccelerationStructure tlas,
    StructuredBuffer<SurfaceCacheCardGpu> cards,
    uint cardCount,
    Texture2D<float4> finalLightingAtlas,
    SamplerState linearClampSampler,
    float3 skyRadiance
)
{
    RayDesc rayDesc;
    rayDesc.Origin = ray.origin;
    rayDesc.Direction = ray.direction;
    rayDesc.TMin = ray.tMin;
    rayDesc.TMax = ray.tMax;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(tlas, RAY_FLAG_FORCE_OPAQUE, 0xFFu, rayDesc);
    query.Proceed();

    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
        return makeGiTraceMiss(ray, skyRadiance, 1u);
    }

    float hitT = query.CommittedRayT();
    float3 hitPos = ray.origin + ray.direction * hitT;
    float3 cardNormal = -ray.direction;
    float3 radiance = evaluateSurfaceCacheHitAtWorldPos(
        hitPos,
        -ray.direction,
        cards,
        cardCount,
        finalLightingAtlas,
        linearClampSampler,
        cardNormal
    );

    GiTraceHit hit;
    hit.hit = true;
    hit.hitT = hitT;
    hit.hitPos = hitPos;
    hit.hitNormal = cardNormal;
    hit.radiance = radiance;
    hit.steps = 1u;
    return hit;
}

#endif   // GP_GI_TRACE_HWRT_HLSLI
