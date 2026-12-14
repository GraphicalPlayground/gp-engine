// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_TRACE_INTERFACE_HLSLI
#define GP_GI_TRACE_INTERFACE_HLSLI

#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"

/// @brief Tracing backend identifiers mirroring `gp::renderer::GiTraceBackend`.
#define GP_GI_TRACE_BACKEND_HZB 0u
#define GP_GI_TRACE_BACKEND_GLOBAL_SDF 1u
#define GP_GI_TRACE_BACKEND_HWRT 2u

/// @brief GPU-visible ray input (32 bytes, mirrors `GiTraceRayGpu`).
struct GiTraceRayGpu
{
    float4 originAndTMin;   ///< xyz = world origin, w = tMin.
    float4 dirAndTMax;      ///< xyz = unit world direction, w = tMax.
};

/// @brief GPU-visible unified ray-trace output (48 bytes, mirrors `GiTraceOutputGpu`).
struct GiTraceOutputGpu
{
    float4 radianceAndHitT;     ///< rgb = surface-cache radiance (or sky on miss), w = hitT.
    float4 hitPosAndHitFlag;    ///< xyz = world hit position, w = 1.0 on hit else 0.0.
    float4 hitNormalAndSteps;   ///< xyz = unit world normal, w = step count.
};

/// @brief In-shader unified ray descriptor shared by all GI tracing backends.
struct GiTraceRay
{
    float3 origin;
    float tMin;
    float3 direction;
    float tMax;
};

/// @brief In-shader unified ray-trace result returned by every GI tracing backend.
struct GiTraceHit
{
    bool hit;
    float hitT;
    float3 hitPos;
    float3 hitNormal;
    float3 radiance;
    uint steps;
};

/// @brief Unpacks a `GiTraceRayGpu` record into a normalized `GiTraceRay`.
GiTraceRay unpackGiTraceRay(GiTraceRayGpu gpuRay)
{
    GiTraceRay ray;
    ray.origin = gpuRay.originAndTMin.xyz;
    ray.tMin = max(gpuRay.originAndTMin.w, 1e-4f);
    ray.direction = normalize(gpuRay.dirAndTMax.xyz);
    ray.tMax = max(gpuRay.dirAndTMax.w, ray.tMin + 1e-4f);
    return ray;
}

/// @brief Creates an empty miss result carrying `skyRadiance`.
GiTraceHit makeGiTraceMiss(GiTraceRay ray, float3 skyRadiance, uint steps)
{
    GiTraceHit result;
    result.hit = false;
    result.hitT = ray.tMax;
    result.hitPos = ray.origin + ray.direction * ray.tMax;
    result.hitNormal = -ray.direction;
    result.radiance = skyRadiance;
    result.steps = steps;
    return result;
}

/// @brief Packs a `GiTraceHit` into the 48-byte `GiTraceOutputGpu` buffer layout.
GiTraceOutputGpu packGiTraceOutput(GiTraceHit hit)
{
    GiTraceOutputGpu outVal;
    outVal.radianceAndHitT = float4(hit.radiance, hit.hitT);
    outVal.hitPosAndHitFlag = float4(hit.hitPos, hit.hit ? 1.0f : 0.0f);
    outVal.hitNormalAndSteps = float4(hit.hitNormal, (float)hit.steps);
    return outVal;
}

#endif   // GP_GI_TRACE_INTERFACE_HLSLI
