// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU-driven instance frustum + previous-frame Hi-Z occlusion culling.
// Writes `DrawIndexedIndirectParameters` into `gIndirectArgs`:
//   - slots [0 .. GP_MAX_CULLED_DRAWS - 1]: main camera view (DepthPrePass, GBuffer, Velocity)
//   - slots [(1 + c) * GP_MAX_CULLED_DRAWS .. + GP_MAX_CULLED_DRAWS - 1]: directional shadow cascades c = 0..3.

#include "DeferredCommon.hlsli"

struct DrawIndexedIndirectArgs
{
    uint indexCountPerInstance;
    uint instanceCount;
    uint startIndexLocation;
    int baseVertexLocation;
    uint startInstanceLocation;
};

float4x4 uPrevViewProj;
float4x4 uCascadeViewProj[GP_SHADOW_CASCADE_COUNT];
float4 uFrustumPlanes[6];                       // Inward-pointing unit planes: dot(p, xyz) + w >= -r is inside.
float4 uCullParams;                             // x: drawCount, y: enableFrustum, z: enableHZB, w: hzbMaxMip.
float4 uHzbSize;                                // xy: HZB mip-0 width/height, zw: unused.
float4 uDrawSpheres[GP_MAX_CULLED_DRAWS];       // xyz: world bounding sphere center, w: radius (<= 0 disables cull).
uint4 uDrawIndexCounts[GP_MAX_CULLED_DRAWS / 4];

[[vk::binding(1)]] Texture2D<float> gPrevHZB;
[[vk::binding(2)]] SamplerState gPointClampSampler;
[[vk::binding(3)]] RWStructuredBuffer<DrawIndexedIndirectArgs> gIndirectArgs;

uint loadIndexCount(uint drawIndex)
{
    const uint4 packed = uDrawIndexCounts[drawIndex >> 2u];
    const uint lane = drawIndex & 3u;
    if (lane == 0u)
    {
        return packed.x;
    }
    if (lane == 1u)
    {
        return packed.y;
    }
    if (lane == 2u)
    {
        return packed.z;
    }
    return packed.w;
}

bool isSphereInMainFrustum(float3 center, float radius)
{
    [unroll]
    for (uint planeIdx = 0u; planeIdx < 6u; ++planeIdx)
    {
        const float4 plane = uFrustumPlanes[planeIdx];
        if (dot(center, plane.xyz) + plane.w < -radius)
        {
            return false;
        }
    }
    return true;
}

bool isSphereOccludedByHZB(float3 center, float radius)
{
    // Slightly inflate radius to stay conservative across small per-frame motion against the previous-frame HZB.
    const float r = radius * 1.15f;
    float2 minNDC = float2(1.0e9f, 1.0e9f);
    float2 maxNDC = float2(-1.0e9f, -1.0e9f);
    float minNDCZ = 1.0f;

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? r : -r,
            (corner & 2u) != 0u ? r : -r,
            (corner & 4u) != 0u ? r : -r
        );
        const float4 clip = mul(uPrevViewProj, float4(center + offset, 1.0f));
        if (clip.w <= 0.001f)
        {
            // Straddles or lies behind the camera near plane: never Hi-Z cull.
            return false;
        }
        const float3 ndc = clip.xyz / clip.w;
        minNDC = min(minNDC, ndc.xy);
        maxNDC = max(maxNDC, ndc.xy);
        minNDCZ = min(minNDCZ, ndc.z);
    }

    if (minNDCZ <= 0.0f)
    {
        return false;
    }

    // Account for Vulkan's negated-height viewport via ndcToUV (flips Y).
    const float2 uvA = ndcToUV(minNDC);
    const float2 uvB = ndcToUV(maxNDC);
    const float2 uvMin = saturate(min(uvA, uvB));
    const float2 uvMax = saturate(max(uvA, uvB));

    const float2 rectPixels = (uvMax - uvMin) * uHzbSize.xy;
    const float maxEdge = max(rectPixels.x, rectPixels.y);
    const float maxMip = uCullParams.w;

    // 4 corner taps at `maxMip` cover at most a 2 * 2^maxMip footprint; skip Hi-Z cull for larger foreground objects.
    if (maxEdge > exp2(maxMip + 1.0f))
    {
        return false;
    }

    const float mip = clamp(ceil(log2(max(maxEdge, 1.0f))), 0.0f, maxMip);
    const float d00 = gPrevHZB.SampleLevel(gPointClampSampler, float2(uvMin.x, uvMin.y), mip);
    const float d10 = gPrevHZB.SampleLevel(gPointClampSampler, float2(uvMax.x, uvMin.y), mip);
    const float d01 = gPrevHZB.SampleLevel(gPointClampSampler, float2(uvMin.x, uvMax.y), mip);
    const float d11 = gPrevHZB.SampleLevel(gPointClampSampler, float2(uvMax.x, uvMax.y), mip);
    const float maxOccludingDepth = max(max(d00, d10), max(d01, d11));

    return minNDCZ > (maxOccludingDepth + 0.0005f);
}

bool isSphereInOrthoCascade(float3 center, float radius, float4x4 cascadeViewProj)
{
    float3 minClip = float3(1.0e9f, 1.0e9f, 1.0e9f);
    float3 maxClip = float3(-1.0e9f, -1.0e9f, -1.0e9f);

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? radius : -radius,
            (corner & 2u) != 0u ? radius : -radius,
            (corner & 4u) != 0u ? radius : -radius
        );
        const float4 clip = mul(cascadeViewProj, float4(center + offset, 1.0f));
        minClip = min(minClip, clip.xyz);
        maxClip = max(maxClip, clip.xyz);
    }

    return (maxClip.x >= -1.0f && minClip.x <= 1.0f) &&
           (maxClip.y >= -1.0f && minClip.y <= 1.0f) &&
           (maxClip.z >= 0.0f && minClip.z <= 1.0f);
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint drawIndex = dtid.x;
    const uint drawCount = uint(uCullParams.x);
    if (drawIndex >= drawCount || drawIndex >= GP_MAX_CULLED_DRAWS)
    {
        return;
    }

    const uint indexCount = loadIndexCount(drawIndex);
    const float4 sphere = uDrawSpheres[drawIndex];
    const float3 center = sphere.xyz;
    const float radius = sphere.w;
    const bool frustumEnabled = (uCullParams.y > 0.5f) && (radius > 0.0f);
    const bool hzbEnabled = (uCullParams.z > 0.5f) && (radius > 0.0f);

    // Main camera visibility.
    bool mainVisible = true;
    if (frustumEnabled)
    {
        mainVisible = isSphereInMainFrustum(center, radius);
    }
    if (mainVisible && hzbEnabled)
    {
        if (isSphereOccludedByHZB(center, radius))
        {
            mainVisible = false;
        }
    }

    DrawIndexedIndirectArgs mainArgs;
    mainArgs.indexCountPerInstance = indexCount;
    mainArgs.instanceCount = mainVisible ? 1u : 0u;
    mainArgs.startIndexLocation = 0u;
    mainArgs.baseVertexLocation = 0;
    mainArgs.startInstanceLocation = 0u;
    gIndirectArgs[drawIndex] = mainArgs;

    // Shadow cascade visibility (cascades 0..3).
    [unroll]
    for (uint c = 0u; c < GP_SHADOW_CASCADE_COUNT; ++c)
    {
        bool cascadeVisible = true;
        if (frustumEnabled)
        {
            cascadeVisible = isSphereInOrthoCascade(center, radius, uCascadeViewProj[c]);
        }

        DrawIndexedIndirectArgs cascadeArgs;
        cascadeArgs.indexCountPerInstance = indexCount;
        cascadeArgs.instanceCount = cascadeVisible ? 1u : 0u;
        cascadeArgs.startIndexLocation = 0u;
        cascadeArgs.baseVertexLocation = 0;
        cascadeArgs.startInstanceLocation = 0u;
        gIndirectArgs[(1u + c) * GP_MAX_CULLED_DRAWS + drawIndex] = cascadeArgs;
    }
}
