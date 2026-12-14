// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Bounding-sphere visibility tests shared by instance culling, cluster culling and cluster DAG traversal.
//
// Every test reads one `CullingViewParams`. Each pass fills it from its own `$Globals` (their layouts differ per pass),
// so the tests never touch a pass's globals and the same code runs for the main view, a shadow view, or a test probe.
// All tests are conservative: when a test cannot decide (sphere crossing the near plane, mirrored transform, a
// footprint the HZB cannot cover), it keeps the sphere.
//
// Conventions: Reverse-Z (near depth 1, far depth 0), inward-pointing frustum planes, and the flipped-Y framebuffer UV
// of `ScreenSpace.hlsli`. The HZB stores the **farthest** (minimum) depth of each footprint.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/culling/CullingCommon.hlsli"`.

#pragma once

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/RenderCore/scene/ScreenSpace.hlsli"

// Clip `w` below which a projected corner counts as behind the eye: the sphere then crosses the near plane.
static const float kCullingMinClipW = 0.001f;

// Depth slack of the HZB test: a sphere must be this much farther than the occluder to be culled.
static const float kHzbDepthBias = 0.0005f;

/// One view's culling inputs. Fields a pass never tests (an instance pass has no subpixel test) may stay zero.
struct CullingViewParams
{
    float4x4 viewProj;          // Unjittered view-projection of the subpixel test.
    float4x4 hzbViewProj;       // View-projection the HZB was built with (previous frame in pass 1).
    float4 frustumPlanes[6];    // Inward unit planes: `dot(p, xyz) + w >= 0` is inside.
    float3 cameraPosition;      // World-space eye of the normal-cone test.
    float2 viewportSize;        // Render target size in pixels (subpixel test).
    float2 hzbSize;             // HZB mip-0 size in texels.
    float hzbMaxMip;            // Coarsest HZB mip.
};

/// True when the sphere touches the inside of all six frustum planes.
bool isSphereInFrustum(CullingViewParams view, float3 center, float radius)
{
    [unroll]
    for (uint planeIndex = 0u; planeIndex < 6u; ++planeIndex)
    {
        const float4 plane = view.frustumPlanes[planeIndex];
        if (dot(center, plane.xyz) + plane.w < -radius)
        {
            return false;
        }
    }
    return true;
}

/// True when every triangle of a cluster faces away from the eye, from the cluster's normal cone (axis in local space,
/// `coneCutoff = cos(halfAngle)` style bound; `>= 0.9999` means no usable cone).
bool isConeBackfacing(
    CullingViewParams view,
    PackedTransform3x4 worldFromLocal,
    float3 worldCenter,
    float worldRadius,
    float3 localConeAxis,
    float coneCutoff
)
{
    if (coneCutoff >= 0.9999f)
    {
        return false;
    }

    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);

    // A non-positive determinant mirrors the winding: skip the test rather than reason about flipped cones.
    const float det = dot(col0, cross(col1, col2));
    if (det <= 1.0e-6f)
    {
        return false;
    }

    // The cofactor matrix transforms normals correctly under non-uniform scale.
    const float3 transformedAxis =
        cross(col1, col2) * localConeAxis.x + cross(col2, col0) * localConeAxis.y + cross(col0, col1) * localConeAxis.z;
    const float axisLength = length(transformedAxis);
    if (axisLength <= 1.0e-6f)
    {
        return false;
    }
    const float3 worldConeAxis = transformedAxis / axisLength;

    const float3 toCluster = worldCenter - view.cameraPosition;
    const float viewDistance = length(toCluster);
    if (viewDistance <= worldRadius)
    {
        return false;
    }
    return dot(toCluster, worldConeAxis) >= (coneCutoff * viewDistance + worldRadius);
}

/// True when the sphere's projected box covers no pixel center (it would rasterize nothing).
bool isSphereSubpixel(CullingViewParams view, float3 center, float radius)
{
    float2 minNdc = float2(1.0e9f, 1.0e9f);
    float2 maxNdc = float2(-1.0e9f, -1.0e9f);

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? radius : -radius,
            (corner & 2u) != 0u ? radius : -radius,
            (corner & 4u) != 0u ? radius : -radius
        );
        const float4 clip = mul(view.viewProj, float4(center + offset, 1.0f));
        if (clip.w <= kCullingMinClipW)
        {
            return false;
        }
        const float2 ndc = clip.xy / clip.w;
        minNdc = min(minNdc, ndc);
        maxNdc = max(maxNdc, ndc);
    }

    const float2 uvA = ndcToUV(minNdc);
    const float2 uvB = ndcToUV(maxNdc);
    const float2 minPx = min(uvA, uvB) * view.viewportSize;
    const float2 maxPx = max(uvA, uvB) * view.viewportSize;

    // Pixel centers lie at `k + 0.5`; none is covered on an axis where `floor(max - 0.5) < ceil(min - 0.5)`.
    return any(floor(maxPx - 0.5f) < ceil(minPx - 0.5f));
}

/// True when the HZB proves the sphere hidden: its nearest depth is farther than the farthest occluder depth stored
/// over its screen footprint. Picks the mip where the footprint spans at most 2x2 texels and tests 4 corner taps.
bool isSphereOccludedByHZB(
    CullingViewParams view, Texture2D<float> hzb, SamplerState pointClampSampler, float3 center, float radius
)
{
    float2 minNdc = float2(1.0e9f, 1.0e9f);
    float2 maxNdc = float2(-1.0e9f, -1.0e9f);
    float maxNdcZ = 0.0f;

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? radius : -radius,
            (corner & 2u) != 0u ? radius : -radius,
            (corner & 4u) != 0u ? radius : -radius
        );
        const float4 clip = mul(view.hzbViewProj, float4(center + offset, 1.0f));
        if (clip.w <= kCullingMinClipW)
        {
            return false;
        }
        const float3 ndc = clip.xyz / clip.w;
        minNdc = min(minNdc, ndc.xy);
        maxNdc = max(maxNdc, ndc.xy);
        maxNdcZ = max(maxNdcZ, ndc.z);
    }

    // Reverse-Z: the nearest corner has the largest depth; at or past the near plane nothing can occlude it.
    if (maxNdcZ >= 1.0f)
    {
        return false;
    }

    const float2 uvA = ndcToUV(minNdc);
    const float2 uvB = ndcToUV(maxNdc);
    const float2 uvMin = saturate(min(uvA, uvB));
    const float2 uvMax = saturate(max(uvA, uvB));

    // 4 corner taps at mip `m` cover at most `2 * 2^m` texels; a larger footprint cannot be proven hidden.
    const float2 rectTexels = (uvMax - uvMin) * view.hzbSize;
    const float maxEdge = max(rectTexels.x, rectTexels.y);
    if (maxEdge > exp2(view.hzbMaxMip + 1.0f))
    {
        return false;
    }

    const float mip = clamp(ceil(log2(max(maxEdge, 1.0f))), 0.0f, view.hzbMaxMip);
    const float d00 = hzb.SampleLevel(pointClampSampler, float2(uvMin.x, uvMin.y), mip);
    const float d10 = hzb.SampleLevel(pointClampSampler, float2(uvMax.x, uvMin.y), mip);
    const float d01 = hzb.SampleLevel(pointClampSampler, float2(uvMin.x, uvMax.y), mip);
    const float d11 = hzb.SampleLevel(pointClampSampler, float2(uvMax.x, uvMax.y), mip);
    const float farthestOccluderDepth = min(min(d00, d10), min(d01, d11));

    return maxNdcZ < (farthestOccluderDepth - kHzbDepthBias);
}
