// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Two-level GPU cluster culling (RND-804): expands visible instances from `InstanceCull` into individual meshlet
// clusters, rejects clusters via frustum, normal-cone backface, subpixel coverage, and Two-Pass Reverse-Z Hi-Z
// occlusion tests, and emits a compacted cluster draw list (`DrawIndirectArgs` + `VisibleCluster`) for
// `drawIndirectCount`.
//
// Dispatch modes (`uCullFlags.w`):
//   - Pass 1 (`cullPass == 0`):
//       Dispatched as `(maxInstanceCount, 1, 1)` with `[numthreads(64, 1, 1)]`.
//       Workgroup `groupId.x` expands visible instance `gVisibleInstanceArgs[groupId.x]` (guarded by
//       `gInstanceCounts[0]`) across its meshlet range `[firstMeshlet, firstMeshlet + meshletCount)`.
//       Surviving clusters emit to `gVisibleClusters` / `gClusterIndirectArgs` (count slot 0).
//       Clusters passing frustum + normal-cone + subpixel but occluded by previous-frame `gHZB` append to
//       `gPass1OccludedClusters` (`gPass1OccludedClusterCount[0]`).
//   - Pass 2 (`cullPass == 1`):
//       Dispatched as `(max(maxInstanceCount, ceil(maxOccludedClusters / 64)), 2, 1)`:
//       - `groupId.y == 0`: expands Pass-2-disoccluded instances from `gVisibleInstanceArgs` (bound to
//         `DisoccludedIndirectArgs`, guarded by `gInstanceCounts[kDisoccludedCountSlot]`) and tests all active stages
//         against current-frame `HZBPass1`.
//       - `groupId.y == 1`: re-tests Pass-1-occluded clusters `gPass1OccludedClusters[0 .. count - 1]` against
//         current-frame `HZBPass1` (frustum, normal-cone, and subpixel already passed in Pass 1).
//       Surviving Pass 2 clusters emit to BOTH `gClusterIndirectArgs` (count slot 0) and `gDisoccludedClusterArgs`
//       (count slot 1), guaranteeing zero popping on sudden disocclusion.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

static const uint kDisoccludedInstanceCountSlot = 1u + GP_SHADOW_CASCADE_COUNT;
static const uint kClusterCountSlotVisible = 0u;
static const uint kClusterCountSlotDisoccluded = 3u;

static const uint kCullFlagFrustum = 1u << 0u;
static const uint kCullFlagNormalCone = 1u << 1u;
static const uint kCullFlagHZB = 1u << 2u;
static const uint kCullFlagSubpixel = 1u << 3u;
static const uint kCullFlagSplitSwRaster = 1u << 4u;

static const uint kVisibleClusterFlagSwRaster = 1u << 16u;
static const float kSwRasterMaxTriEdgePxSq = 16.0f;      // 4.0 px ^ 2 (sub-pixel / 1-4 px triangles -> SW).
static const float kSwRasterMaxClusterBoundsPx = 64.0f;  // Max cluster screen-space extent for SW compute raster.

static const uint kStatExpanded = 0u;
static const uint kStatFrustumCulled = 1u;
static const uint kStatConeCulled = 2u;
static const uint kStatHzbCulled = 3u;
static const uint kStatSubpixelCulled = 4u;
static const uint kStatVisibleClusters = 5u;
static const uint kStatVisibleTriangles = 6u;
static const uint kStatDisoccludedClusters = 7u;

struct DrawIndexedIndirectArgs
{
    uint indexCountPerInstance;
    uint instanceCount;
    uint startIndexLocation;
    int baseVertexLocation;
    uint startInstanceLocation;
};

struct DrawIndirectArgs
{
    uint vertexCountPerInstance;
    uint instanceCount;
    uint startVertexLocation;
    uint startInstanceLocation;
};

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

struct OccludedClusterRecord
{
    uint instanceIndex;
    uint meshletIndex;
};

float4x4 uViewProj;          // Current unjittered view-projection.
float4x4 uHzbViewProj;       // Pass 1: previous unjittered VP; Pass 2: current unjittered VP.
float4 uFrustumPlanes[6];    // Inward-pointing unit Reverse-Z frustum planes.
float4 uCameraPosition;      // xyz: world-space camera position.
float4 uViewportSize;        // xy: render width/height in pixels, zw: HZB mip-0 width/height.
uint4 uCullFlags;            // x: enableMask, y: hzbMaxMip, z: maxVisibleClusters, w: cullPass (0/1).

[[vk::binding(1)]] Texture2D<float> gHZB;
[[vk::binding(2)]] SamplerState gPointClampSampler;
[[vk::binding(3)]] StructuredBuffer<DrawIndexedIndirectArgs> gVisibleInstanceArgs;
[[vk::binding(4)]] StructuredBuffer<uint> gInstanceCounts;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(7)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(8)]] StructuredBuffer<MeshletBounds> gMeshletBounds;
[[vk::binding(9)]] RWStructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(10)]] RWStructuredBuffer<DrawIndirectArgs> gClusterIndirectArgs;
[[vk::binding(11)]] RWStructuredBuffer<DrawIndirectArgs> gDisoccludedClusterArgs;
[[vk::binding(12)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(13)]] RWStructuredBuffer<OccludedClusterRecord> gPass1OccludedClusters;
[[vk::binding(14)]] RWStructuredBuffer<uint> gPass1OccludedClusterCount;
[[vk::binding(15)]] RWStructuredBuffer<uint> gClusterStats;
[[vk::binding(16)]] RWStructuredBuffer<uint> gSwClusterIndices;
[[vk::binding(17)]] RWStructuredBuffer<uint> gSwIndirectArgs;

bool isSphereInFrustum(float3 center, float radius)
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

bool isConeBackfacing(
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

    // Cofactor (adjugate) of the upper-left 3x3 handles non-uniform scale accurately for normal directions.
    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);

    // Negative determinant mirrors winding; skip cone culling conservatively.
    const float det = dot(col0, cross(col1, col2));
    if (det <= 1.0e-6f)
    {
        return false;
    }

    const float3 adjCol0 = cross(col1, col2);
    const float3 adjCol1 = cross(col2, col0);
    const float3 adjCol2 = cross(col0, col1);
    const float3 transformedAxis =
        adjCol0 * localConeAxis.x + adjCol1 * localConeAxis.y + adjCol2 * localConeAxis.z;
    const float axisLen = length(transformedAxis);
    if (axisLen <= 1.0e-6f)
    {
        return false;
    }
    const float3 worldConeAxis = transformedAxis / axisLen;

    const float3 toCluster = worldCenter - uCameraPosition.xyz;
    const float viewDist = length(toCluster);
    if (viewDist <= worldRadius)
    {
        return false;
    }

    return dot(toCluster, worldConeAxis) >= (coneCutoff * viewDist + worldRadius);
}

bool isSphereSubpixel(float3 center, float radius)
{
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
        const float4 clip = mul(uViewProj, float4(center + offset, 1.0f));
        if (clip.w <= 0.001f)
        {
            return false;
        }
        const float2 ndc = clip.xy / clip.w;
        minNDC = min(minNDC, ndc);
        maxNDC = max(maxNDC, ndc);
    }

    const float2 uvA = ndcToUV(minNDC);
    const float2 uvB = ndcToUV(maxNDC);
    const float2 minPx = min(uvA, uvB) * uViewportSize.xy;
    const float2 maxPx = max(uvA, uvB) * uViewportSize.xy;

    // Pixel centers lie at (k + 0.5). The AABB covers no pixel center if floor(maxPx - 0.5) < ceil(minPx - 0.5).
    return any(floor(maxPx - 0.5f) < ceil(minPx - 0.5f));
}

// Classifies a cluster as HW (false) vs SW compute raster (true) based on projected bounding box & triangle size.
bool isClusterSwRasterCandidate(float3 center, float radius, uint triangleCount, uint meshletFlags)
{
    if (triangleCount == 0u || (meshletFlags & GP_MESHLET_FLAG_ALPHA_MASKED) != 0u)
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
        const float4 clip = mul(uViewProj, float4(center + offset, 1.0f));
        if (clip.w <= 0.001f)
        {
            return false;
        }
        const float2 ndc = clip.xy / clip.w;
        minNDC = min(minNDC, ndc);
        maxNDC = max(maxNDC, ndc);
    }

    const float2 uvA = ndcToUV(minNDC);
    const float2 uvB = ndcToUV(maxNDC);
    const float2 screenSizePx = abs(uvB - uvA) * uViewportSize.xy;
    if (max(screenSizePx.x, screenSizePx.y) > kSwRasterMaxClusterBoundsPx)
    {
        return false;
    }
    const float areaPx = max(screenSizePx.x, 1.0f) * max(screenSizePx.y, 1.0f);
    const float avgTriEdgeSq = (2.0f * areaPx) / float(triangleCount);
    return avgTriEdgeSq <= kSwRasterMaxTriEdgePxSq;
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

    const float2 uvA = ndcToUV(minNDC);
    const float2 uvB = ndcToUV(maxNDC);
    const float2 uvMin = saturate(min(uvA, uvB));
    const float2 uvMax = saturate(max(uvA, uvB));

    const float2 rectPixels = (uvMax - uvMin) * uViewportSize.zw;
    const float maxEdge = max(rectPixels.x, rectPixels.y);
    const float maxMip = float(uCullFlags.y);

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

void computeWorldSphere(
    PackedTransform3x4 worldFromLocal,
    MeshletBounds bounds,
    out float3 outWorldCenter,
    out float outWorldRadius
)
{
    outWorldCenter = transformPoint(worldFromLocal, bounds.center);
    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);
    const float maxScale = max(length(col0), max(length(col1), length(col2)));
    outWorldRadius = bounds.radius * maxScale;
}

void emitVisibleCluster(
    uint instanceIndex,
    uint globalMeshletIndex,
    uint materialIndex,
    uint meshletFlags,
    uint triangleCount,
    bool isSwRaster,
    bool emitDisoccluded
)
{
    const uint maxClusters = uCullFlags.z;
    const bool splitSwOnly = ((uCullFlags.x & kCullFlagSplitSwRaster) != 0u) && isSwRaster;
    const uint packedFlags = meshletFlags | (isSwRaster ? kVisibleClusterFlagSwRaster : 0u);

    uint outSlot = 0u;
    InterlockedAdd(gClusterStats[kStatVisibleClusters], 1u, outSlot);
    if (outSlot >= maxClusters)
    {
        return;
    }

    VisibleCluster vc;
    vc.instanceIndex = instanceIndex;
    vc.meshletIndex = globalMeshletIndex;
    vc.materialIndex = materialIndex;
    vc.flags = packedFlags;
    gVisibleClusters[outSlot] = vc;

    InterlockedAdd(gClusterStats[kStatVisibleTriangles], triangleCount);

    if (isSwRaster)
    {
        uint swSlot = 0u;
        InterlockedAdd(gSwIndirectArgs[0u], 1u, swSlot);
        if (swSlot < maxClusters)
        {
            gSwClusterIndices[swSlot] = outSlot;
        }
    }

    if (!splitSwOnly)
    {
        uint hwSlot = 0u;
        InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotVisible], 1u, hwSlot);
        if (hwSlot < maxClusters)
        {
            DrawIndirectArgs drawArgs;
            drawArgs.vertexCountPerInstance = triangleCount * 3u;
            drawArgs.instanceCount = 1u;
            drawArgs.startVertexLocation = 0u;
            drawArgs.startInstanceLocation = outSlot;
            gClusterIndirectArgs[hwSlot] = drawArgs;

            if (emitDisoccluded)
            {
                uint disoccSlot = 0u;
                InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotDisoccluded], 1u, disoccSlot);
                if (disoccSlot < maxClusters)
                {
                    gDisoccludedClusterArgs[disoccSlot] = drawArgs;
                }
                InterlockedAdd(gClusterStats[kStatDisoccludedClusters], 1u);
            }
        }
    }
}

void testAndEmitCluster(
    uint instanceIndex,
    uint globalMeshletIndex,
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    bool isPass2
)
{
    const Meshlet m = gMeshlets[globalMeshletIndex];
    const uint triangleCount = getMeshletTriangleCount(m);
    if (triangleCount == 0u)
    {
        return;
    }

    const uint meshletFlags = getMeshletFlags(m);
    const MeshletBounds bounds = gMeshletBounds[globalMeshletIndex];

    InterlockedAdd(gClusterStats[kStatExpanded], 1u);

    float3 worldCenter;
    float worldRadius;
    computeWorldSphere(worldFromLocal, bounds, worldCenter, worldRadius);

    const uint enableMask = uCullFlags.x;
    const bool hasValidSphere = (worldRadius > 0.0f);

    if (hasValidSphere && (enableMask & kCullFlagFrustum) != 0u)
    {
        if (!isSphereInFrustum(worldCenter, worldRadius))
        {
            InterlockedAdd(gClusterStats[kStatFrustumCulled], 1u);
            return;
        }
    }

    if (hasValidSphere && (enableMask & kCullFlagNormalCone) != 0u &&
        (meshletFlags & GP_MESHLET_FLAG_DOUBLE_SIDED) == 0u)
    {
        if (isConeBackfacing(worldFromLocal, worldCenter, worldRadius, bounds.coneAxis, bounds.coneCutoff))
        {
            InterlockedAdd(gClusterStats[kStatConeCulled], 1u);
            return;
        }
    }

    if (hasValidSphere && (enableMask & kCullFlagSubpixel) != 0u)
    {
        if (isSphereSubpixel(worldCenter, worldRadius))
        {
            InterlockedAdd(gClusterStats[kStatSubpixelCulled], 1u);
            return;
        }
    }

    if (hasValidSphere && (enableMask & kCullFlagHZB) != 0u)
    {
        const float radiusScale = isPass2 ? 1.01f : 1.05f;
        if (isSphereOccludedByHZB(worldCenter, worldRadius, radiusScale))
        {
            InterlockedAdd(gClusterStats[kStatHzbCulled], 1u);
            if (!isPass2)
            {
                uint occludedSlot = 0u;
                InterlockedAdd(gPass1OccludedClusterCount[0u], 1u, occludedSlot);
                if (occludedSlot < uCullFlags.z)
                {
                    OccludedClusterRecord rec;
                    rec.instanceIndex = instanceIndex;
                    rec.meshletIndex = globalMeshletIndex;
                    gPass1OccludedClusters[occludedSlot] = rec;
                }
            }
            return;
        }
    }

    const uint lodBits = ((instance.flags >> 8u) & 0xFu) << 20u;
    const bool isSwRaster =
        hasValidSphere && isClusterSwRasterCandidate(worldCenter, worldRadius, triangleCount, meshletFlags);
    emitVisibleCluster(
        instanceIndex, globalMeshletIndex, instance.materialIndex, meshletFlags | lodBits, triangleCount, isSwRaster, isPass2
    );
}

[numthreads(64, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint3 dtid : SV_DispatchThreadID)
{
    const bool isPass2 = (uCullFlags.w != 0u);

    if (isPass2 && groupId.y == 1u)
    {
        // Pass 2B: re-test Pass-1-occluded clusters against current-frame HZBPass1.
        const uint occludedCount = gPass1OccludedClusterCount[0u];
        const uint idx = dtid.x;
        if (idx >= occludedCount)
        {
            return;
        }

        const OccludedClusterRecord rec = gPass1OccludedClusters[idx];
        const SceneInstanceData instance = gInstanceData[rec.instanceIndex];
        const PackedTransform3x4 worldFromLocal = gWorldFromLocal[rec.instanceIndex];
        const Meshlet m = gMeshlets[rec.meshletIndex];
        const uint triangleCount = getMeshletTriangleCount(m);
        if (triangleCount == 0u)
        {
            return;
        }

        const MeshletBounds bounds = gMeshletBounds[rec.meshletIndex];
        float3 worldCenter;
        float worldRadius;
        computeWorldSphere(worldFromLocal, bounds, worldCenter, worldRadius);

        const bool hzbEnabled = ((uCullFlags.x & kCullFlagHZB) != 0u) && (worldRadius > 0.0f);
        if (hzbEnabled && isSphereOccludedByHZB(worldCenter, worldRadius, 1.01f))
        {
            InterlockedAdd(gClusterStats[kStatHzbCulled], 1u);
            return;
        }

        const uint meshletFlags = getMeshletFlags(m);
        const uint lodBits = ((instance.flags >> 8u) & 0xFu) << 20u;
        const bool isSwRaster =
            (worldRadius > 0.0f) && isClusterSwRasterCandidate(worldCenter, worldRadius, triangleCount, meshletFlags);
        emitVisibleCluster(
            rec.instanceIndex,
            rec.meshletIndex,
            instance.materialIndex,
            meshletFlags | lodBits,
            triangleCount,
            isSwRaster,
            true
        );
        return;
    }

    // Pass 1 (groupId.y == 0) or Pass 2A (disoccluded instances, groupId.y == 0):
    // 1 workgroup per visible instance, striding across its meshlet range.
    const uint instanceCountSlot = isPass2 ? kDisoccludedInstanceCountSlot : 0u;
    const uint visibleInstanceCount = gInstanceCounts[instanceCountSlot];
    const uint visibleSlot = groupId.x;
    if (visibleSlot >= visibleInstanceCount)
    {
        return;
    }

    const uint instanceIndex = gVisibleInstanceArgs[visibleSlot].startInstanceLocation;
    const SceneInstanceData instance = gInstanceData[instanceIndex];
    const uint firstMeshlet = instance.meshletRange.x;
    const uint meshletCount = instance.meshletRange.y;
    if (meshletCount == 0u)
    {
        return;
    }

    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[instanceIndex];
    for (uint localM = gtid.x; localM < meshletCount; localM += 64u)
    {
        testAndEmitCluster(instanceIndex, firstMeshlet + localM, instance, worldFromLocal, isPass2);
    }
}
