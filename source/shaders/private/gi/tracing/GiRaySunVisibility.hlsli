// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_RAY_SUN_VISIBILITY_HLSLI
#define GP_GI_RAY_SUN_VISIBILITY_HLSLI

/// Length of a ray through the scene, in meters: past it only the sky is left.
#define GP_GI_RAY_LENGTH 1000.0f

/// Traces a shadow ray from a GI ray's hit point toward the sun: 1 when the sun reaches it, else 0.
/// Rays that hit on screen read shadowed scene color, so without this a wall would change light as it leaves the screen.
float traceGiHitSunVisibility(RaytracingAccelerationStructure tlas, float3 hitPos, float3 hitNormal, float3 sunDir)
{
    RayDesc shadowRay;
    shadowRay.Origin = hitPos + hitNormal * 0.02f;
    shadowRay.Direction = sunDir;
    shadowRay.TMin = 0.01f;
    shadowRay.TMax = GP_GI_RAY_LENGTH;

    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(tlas, RAY_FLAG_NONE, 0xFFu, shadowRay);
    query.Proceed();
    return (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 0.0f : 1.0f;
}

#endif   // GP_GI_RAY_SUN_VISIBILITY_HLSLI
