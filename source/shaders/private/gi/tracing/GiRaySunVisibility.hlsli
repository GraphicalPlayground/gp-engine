// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_RAY_SUN_VISIBILITY_HLSLI
#define GP_GI_RAY_SUN_VISIBILITY_HLSLI

/// Length of a ray through the scene, in meters: past it only the sky is left.
#define GP_GI_RAY_LENGTH 1000.0f

/// Distance in meters a new ray starts above the triangle a GI ray hit. Hits lie exactly on the traced triangles, so this
/// can be small: a longer step, or a skipped first stretch, carries rays through the next wall in the corners of a room.
static const float kGiRaySurfaceOffset = 0.002f;

/// Traces a shadow ray from a GI ray's hit point along `direction`, `hitNormal` being the side of the triangle it hit: 1
/// when nothing lies within `maxDistance`, else 0.
float traceGiHitVisibility(
    RaytracingAccelerationStructure tlas, float3 hitPos, float3 hitNormal, float3 direction, float maxDistance
)
{
    RayDesc shadowRay;
    shadowRay.Origin = hitPos + hitNormal * kGiRaySurfaceOffset;
    shadowRay.Direction = direction;
    shadowRay.TMin = 0.0f;
    shadowRay.TMax = max(maxDistance, 0.01f);

    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(tlas, RAY_FLAG_NONE, 0xFFu, shadowRay);
    query.Proceed();
    return (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 0.0f : 1.0f;
}

/// Visibility of the sun from a GI ray's hit point.
/// Rays that hit on screen read shadowed scene color, so without this a wall would change light as it leaves the screen.
float traceGiHitSunVisibility(RaytracingAccelerationStructure tlas, float3 hitPos, float3 hitNormal, float3 sunDir)
{
    return traceGiHitVisibility(tlas, hitPos, hitNormal, sunDir, GP_GI_RAY_LENGTH);
}

#endif   // GP_GI_RAY_SUN_VISIBILITY_HLSLI
