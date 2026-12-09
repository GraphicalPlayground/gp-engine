// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU-driven two-pass instance frustum + Hi-Z occlusion culling with indirect draw compaction.
// Writes compacted `DrawIndexedIndirectParameters` into `gIndirectArgs` / `gDisoccludedIndirectArgs` and exact per-view
// visible counts into `gIndirectCounts` (consumed by `vkCmdDrawIndexedIndirectCount`):
//   - view 0: main camera view (`DepthPrePass` Pass 1, then Pass 2 appends disoccluded draws for `GBuffer` & `Velocity`)
//   - views 1..4: directional shadow cascades `c = 0..3`, args at `[(1 + c) * viewStride .. + viewStride - 1]`
//   - count slot 5: Pass 2 newly disoccluded draw count (consumed by `DepthPrePassPass2` with `gDisoccludedIndirectArgs`).
//
// Pass 1 (`uHzbSize.w < 0.5`): Frustum-culls every draw and tests against previous-frame `gHZB` (`uHzbViewProj` =
//   previous unjittered VP). Visible draws emit into view 0; frustum-visible draws occluded by `gHZB` append their
//   `drawIndex` into `gPass1OccludedIndices` (`gPass1OccludedCount[0]`). Also culls shadow cascades 0..3.
// Pass 2 (`uHzbSize.w >= 0.5`): Re-tests only `gPass1OccludedIndices[0 .. gPass1OccludedCount[0] - 1]` against
//   current-frame `HZBPass1` (`uHzbViewProj` = current unjittered VP). Any newly disoccluded draw emits into both
//   `gDisoccludedIndirectArgs` (count slot 5, for `DepthPrePassPass2`) and `gIndirectArgs` view 0 (for `GBuffer` /
//   `Velocity`), guaranteeing zero popping on sudden disocclusion.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

static const uint kDisoccludedCountSlot = 1u + GP_SHADOW_CASCADE_COUNT;

struct DrawIndexedIndirectArgs
{
    uint indexCountPerInstance;
    uint instanceCount;
    uint startIndexLocation;
    int baseVertexLocation;
    uint startInstanceLocation;
};

float4x4 uHzbViewProj;                          // Pass 1: prev unjittered VP; Pass 2: current unjittered VP.
float4x4 uCascadeViewProj[GP_SHADOW_CASCADE_COUNT];
float4 uFrustumPlanes[6];                       // Inward-pointing unit planes: dot(p, xyz) + w >= -r is inside.
float4 uCullParams;                             // x: drawCount, y: enableFrustum, z: enableHZB, w: hzbMaxMip.
float4 uHzbSize;                                // xy: HZB mip-0 width/height, z: indirectViewStride, w: cullPass (0/1).

[[vk::binding(1)]] Texture2D<float> gHZB;
[[vk::binding(2)]] SamplerState gPointClampSampler;
[[vk::binding(3)]] RWStructuredBuffer<DrawIndexedIndirectArgs> gIndirectArgs;
[[vk::binding(4)]] StructuredBuffer<float4> gInstanceBounds;   // xyz: world sphere center, w: radius (<= 0: no cull).
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] RWStructuredBuffer<uint> gIndirectCounts;
[[vk::binding(7)]] RWStructuredBuffer<uint> gPass1OccludedIndices;
[[vk::binding(8)]] RWStructuredBuffer<uint> gPass1OccludedCount;
[[vk::binding(9)]] RWStructuredBuffer<DrawIndexedIndirectArgs> gDisoccludedIndirectArgs;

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

bool isSphereOccludedByHZB(float3 center, float radius, float radiusScale)
{
    const float r = radius * radiusScale;
    float2 minNDC = float2(1.0e9f, 1.0e9f);
    float2 maxNDC = float2(-1.0e9f, -1.0e9f);
    float maxNDCZ = 0.0f;

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? r : -r,
            (corner & 2u) != 0u ? r : -r,
            (corner & 4u) != 0u ? r : -r
        );
        const float4 clip = mul(uHzbViewProj, float4(center + offset, 1.0f));
        if (clip.w <= 0.001f)
        {
            // Straddles or lies behind the camera near plane: never Hi-Z cull.
            return false;
        }
        const float3 ndc = clip.xyz / clip.w;
        minNDC = min(minNDC, ndc.xy);
        maxNDC = max(maxNDC, ndc.xy);
        maxNDCZ = max(maxNDCZ, ndc.z);
    }

    if (maxNDCZ >= 1.0f)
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

    // 4 corner taps at `maxMip` cover at most a 2 * 2^maxMip footprint (full screen for a 1x1-terminated pyramid).
    if (maxEdge > exp2(maxMip + 1.0f))
    {
        return false;
    }

    const float mip = clamp(ceil(log2(max(maxEdge, 1.0f))), 0.0f, maxMip);
    const float d00 = gHZB.SampleLevel(gPointClampSampler, float2(uvMin.x, uvMin.y), mip);
    const float d10 = gHZB.SampleLevel(gPointClampSampler, float2(uvMax.x, uvMin.y), mip);
    const float d01 = gHZB.SampleLevel(gPointClampSampler, float2(uvMin.x, uvMax.y), mip);
    const float d11 = gHZB.SampleLevel(gPointClampSampler, float2(uvMax.x, uvMax.y), mip);
    const float minOccludingDepth = min(min(d00, d10), min(d01, d11));

    return maxNDCZ < (minOccludingDepth - 0.0005f);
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

DrawIndexedIndirectArgs makeIndirectArgs(SceneInstanceData instance, uint drawIndex)
{
    DrawIndexedIndirectArgs args;
    args.indexCountPerInstance = instance.indexCount;
    args.instanceCount = 1u;
    args.startIndexLocation = instance.firstIndex;
    args.baseVertexLocation = 0;         // Mesh-local indices: vertex stages add per-stream GeometryPool offsets.
    args.startInstanceLocation = drawIndex;   // Read back as `BaseInstance`: GPU Scene draw slot.
    return args;
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const bool isPass2 = (uHzbSize.w >= 0.5f);
    if (isPass2)
    {
        const uint occludedCount = gPass1OccludedCount[0u];
        if (dtid.x >= occludedCount)
        {
            return;
        }

        const uint targetDrawIndex = gPass1OccludedIndices[dtid.x];
        const SceneInstanceData instance = gInstanceData[targetDrawIndex];
        if (instance.indexCount < 3u)
        {
            return;
        }

        const float4 sphere = gInstanceBounds[targetDrawIndex];
        const bool hzbEnabled = (uCullParams.z > 0.5f) && (sphere.w > 0.0f);
        const bool stillOccluded = hzbEnabled && isSphereOccludedByHZB(sphere.xyz, sphere.w, 1.02f);
        if (!stillOccluded)
        {
            const DrawIndexedIndirectArgs args = makeIndirectArgs(instance, targetDrawIndex);

            uint disoccSlot = 0u;
            InterlockedAdd(gIndirectCounts[kDisoccludedCountSlot], 1u, disoccSlot);
            gDisoccludedIndirectArgs[disoccSlot] = args;

            uint mainSlot = 0u;
            InterlockedAdd(gIndirectCounts[0u], 1u, mainSlot);
            gIndirectArgs[mainSlot] = args;
        }
        return;
    }

    // Pass 1: frustum cull + previous-frame Hi-Z occlusion + shadow cascade frustum cull.
    const uint drawIndex = dtid.x;
    const uint drawCount = uint(uCullParams.x);
    if (drawIndex >= drawCount)
    {
        return;
    }

    const SceneInstanceData instance = gInstanceData[drawIndex];
    if (instance.indexCount < 3u)
    {
        return;
    }

    const uint viewStride = max(uint(uHzbSize.z), 1u);
    const float4 sphere = gInstanceBounds[drawIndex];
    const float3 center = sphere.xyz;
    const float radius = sphere.w;
    const bool frustumEnabled = (uCullParams.y > 0.5f) && (radius > 0.0f);
    const bool hzbEnabled = (uCullParams.z > 0.5f) && (radius > 0.0f);

    bool inFrustum = true;
    if (frustumEnabled)
    {
        inFrustum = isSphereInMainFrustum(center, radius);
    }
    if (inFrustum)
    {
        const bool occludedPrev = hzbEnabled && isSphereOccludedByHZB(center, radius, 1.15f);
        if (occludedPrev)
        {
            uint occludedSlot = 0u;
            InterlockedAdd(gPass1OccludedCount[0u], 1u, occludedSlot);
            gPass1OccludedIndices[occludedSlot] = drawIndex;
        }
        else
        {
            uint outSlot = 0u;
            InterlockedAdd(gIndirectCounts[0u], 1u, outSlot);
            gIndirectArgs[outSlot] = makeIndirectArgs(instance, drawIndex);
        }
    }

    // Shadow cascade visibility (cascades 0..3) -> compacted into views 1..4.
    [unroll]
    for (uint c = 0u; c < GP_SHADOW_CASCADE_COUNT; ++c)
    {
        bool cascadeVisible = true;
        if (frustumEnabled)
        {
            cascadeVisible = isSphereInOrthoCascade(center, radius, uCascadeViewProj[c]);
        }
        if (cascadeVisible)
        {
            const uint viewIndex = 1u + c;
            uint outSlot = 0u;
            InterlockedAdd(gIndirectCounts[viewIndex], 1u, outSlot);
            gIndirectArgs[viewIndex * viewStride + outSlot] = makeIndirectArgs(instance, drawIndex);
        }
    }
}
