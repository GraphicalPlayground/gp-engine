// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Decides whether last frame showed the same surface before a temporal pass reuses what it stored there. A motion
// vector only tells where a surface would have been: when something covered it, that pixel holds the light of the cover.

#ifndef GP_HISTORY_REPROJECTION_HLSLI
#define GP_HISTORY_REPROJECTION_HLSLI

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

// Largest distance to the surface plane that still counts as the same surface, as a fraction of the view distance.
static const float kHistoryPlaneTolerance = 0.02f;

/// @brief Returns true when `prevPixel` showed the plane through `worldPos` last frame.
/// @details Compares against the plane rather than the point, so surfaces seen at a grazing angle keep their history.
bool isPreviousSurface(
    int2 prevPixel,
    float2 screenSize,
    float3 worldPos,
    float3 normal,
    float planeTolerance,
    Texture2D<float> prevSceneDepth,
    float4x4 invPrevViewProj
)
{
    const float prevDepth = prevSceneDepth.Load(int3(prevPixel, 0));
    if (prevDepth <= 1e-6f)
    {
        return false;
    }
    const float2 prevNdc = uvToNDC((float2(prevPixel) + 0.5f) / screenSize);
    const float4 prevWorld = mul(invPrevViewProj, float4(prevNdc, prevDepth, 1.0f));
    // The homogeneous `w` of an unprojected point is one over its view distance.
    const float viewDistance = 1.0f / prevWorld.w;
    return abs(dot(prevWorld.xyz * viewDistance - worldPos, normal)) <= viewDistance * planeTolerance;
}

/// @brief Finds the pixel that showed this surface last frame, at `prevUv` or right next to it.
/// @details The neighbors matter for leaves and railings, whose edges move by a pixel with the camera jitter.
/// @return False when the surface was off screen or covered, so there is no history to reuse.
bool findPreviousSurfacePixel(
    float2 prevUv,
    float2 screenSize,
    float3 worldPos,
    float3 normal,
    Texture2D<float> prevSceneDepth,
    float4x4 invPrevViewProj,
    out int2 prevPixel
)
{
    prevPixel = int2(floor(prevUv * screenSize));
    if (any(prevUv < 0.0f) || any(prevUv >= 1.0f))
    {
        return false;
    }

    static const int2 kOffsets[9] = { int2(0, 0),  int2(1, 0),  int2(-1, 0), int2(0, 1), int2(0, -1),
                                      int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1) };
    const int2 centerPixel = prevPixel;
    const int2 maxPixel = int2(screenSize) - 1;
    for (uint i = 0u; i < 9u; ++i)
    {
        prevPixel = clamp(centerPixel + kOffsets[i], int2(0, 0), maxPixel);
        if (isPreviousSurface(
                prevPixel, screenSize, worldPos, normal, kHistoryPlaneTolerance, prevSceneDepth, invPrevViewProj
            ))
        {
            return true;
        }
    }
    return false;
}

#endif   // GP_HISTORY_REPROJECTION_HLSLI
