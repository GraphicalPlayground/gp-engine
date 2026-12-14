// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// HW vs SW raster routing of one visible cluster, shared by `ClusterCull.hlsl` and `ClusterDagTraverse.hlsl`.
//
// `MicropolyRaster.hlsl` does not clip: it drops any triangle with a vertex at `w <= 0` and any pixel past the
// Reverse-Z near plane (`depth > 1`). A cluster that straddles the near plane would lose pixels the HW rasterizer
// keeps, so the classifier only routes clusters whose whole bounding cube lies in front of the near plane.

#pragma once

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

static const float kSwRasterMaxTriEdgePxSq = 16.0f;      // 4.0 px ^ 2 (sub-pixel / 1-4 px triangles -> SW).
// Max cluster screen-space extent for SW compute raster. Every triangle lies inside the cluster's projected bounds, so
// this also caps every SW triangle at 32 px: half the 64 px exact range of `raster/RasterTriangle.hlsli`, and small
// enough that one large triangle cannot stall its wave. Larger triangles go to the HW rasterizer.
// shortcut: bounds-based, so a wide cluster of tiny triangles also goes to HW; store a cooked per-cluster max edge
// length if the SW share drops on real scenes.
static const float kSwRasterMaxClusterBoundsPx = 32.0f;

/// True when a projected bounding-cube corner is behind the eye or past the Reverse-Z near plane (`z > w`).
bool isClipCornerBeforeNearPlane(float4 clip)
{
    return clip.w <= 0.001f || clip.z > clip.w;
}

/// Classifies a cluster as HW (false) vs SW compute raster (true) from its projected bounding cube and triangle size.
bool isClusterSwRasterCandidate(
    float4x4 viewProj, float2 viewportSize, float3 center, float radius, uint triangleCount, uint meshletFlags)
{
    // Both opaque and alpha-masked micropolygon clusters are eligible for SW raster; `RasterBinBuild.hlsl` separates
    // them into fixed-function vs masked SW bins (P3.7).
    if (triangleCount == 0u)
    {
        return false;
    }

    float2 minNDC = float2(1.0e9f, 1.0e9f);
    float2 maxNDC = float2(-1.0e9f, -1.0e9f);
    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? radius : -radius,
            (corner & 2u) != 0u ? radius : -radius,
            (corner & 4u) != 0u ? radius : -radius
        );
        const float4 clip = mul(viewProj, float4(center + offset, 1.0f));
        if (isClipCornerBeforeNearPlane(clip))
        {
            return false;
        }
        const float2 ndc = clip.xy / clip.w;
        minNDC = min(minNDC, ndc);
        maxNDC = max(maxNDC, ndc);
    }

    const float2 uvA = ndcToUV(minNDC);
    const float2 uvB = ndcToUV(maxNDC);
    const float2 screenSizePx = abs(uvB - uvA) * viewportSize;
    if (max(screenSizePx.x, screenSizePx.y) > kSwRasterMaxClusterBoundsPx)
    {
        return false;
    }
    const float areaPx = max(screenSizePx.x, 1.0f) * max(screenSizePx.y, 1.0f);
    const float avgTriEdgeSq = (2.0f * areaPx) / float(triangleCount);
    return avgTriEdgeSq <= kSwRasterMaxTriEdgePxSq;
}
