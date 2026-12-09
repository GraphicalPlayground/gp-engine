// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Cluster DAG traversal pass (RND-1004): multi-pass indirect BFS over `ClusterHierarchyNode` BVH per visible
// instance, applying Two-Pass Reverse-Z Hi-Z culling at both BVH node and cluster granularity, and selecting the
// exact crack-free LOD cut where `projectedClusterError <= threshold && projectedParentError > threshold`.
//
// Entry points:
//   - `seedCS`         : seeds `gOutQueue` with one root `(instanceIndex, rootNodeIndex)` per visible DAG instance.
//   - `clearQueueCS`   : resets ping-pong `gOutQueueArgs` to `{ 0, 1, 1, 0 }` before each BFS level dispatch.
//   - `traverseNodeCS` : indirect-dispatched per BFS level (`dispatchIndirectComputeShader(gInQueueArgs, 0)`),
//                        traversing internal BVH nodes into `gOutQueue` and emitting surviving cut clusters into
//                        `gVisibleClusters` + `gClusterIndirectArgs` (same format as `ClusterCull.hlsl`).

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

static const uint kDagLeafSourceGroup = 0xFFFFFFFFu;
static const uint kClusterCountSlotVisible = 0u;
static const uint kClusterCountSlotDisoccluded = 3u;
static const uint kQueueReadyBit = 0x80000000u;
static const uint kQueueSectionMask = 0xFFFFu;

static const uint kCullFlagFrustum = 1u << 0u;
static const uint kCullFlagNormalCone = 1u << 1u;
static const uint kCullFlagHZB = 1u << 2u;
static const uint kCullFlagSubpixel = 1u << 3u;
static const uint kCullFlagSplitSwRaster = 1u << 4u;
static const uint kCullFlagPageStreaming = 1u << 5u;

static const uint kVisibleClusterFlagSwRaster = 1u << 16u;
static const uint kVisibleClusterFlagPaged = 1u << 17u;
static const uint kVisibleClusterLodShift = 20u;
static const uint kVisibleClusterLodMask = 0xFu;
static const float kSwRasterMaxTriEdgePxSq = 16.0f;
static const float kSwRasterMaxClusterBoundsPx = 64.0f;

static const uint kStatNodesVisited = 0u;
static const uint kStatNodesPrunedByError = 1u;
static const uint kStatNodesFrustumCulled = 2u;
static const uint kStatNodesHzbCulled = 3u;
static const uint kStatGroupsEvaluated = 4u;
static const uint kStatClustersSelected = 5u;
static const uint kStatClustersCulled = 6u;
static const uint kStatVisibleTriangles = 7u;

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

struct ClusterDagInstanceRecord
{
    uint instanceIndex;
    uint rootNodeIndex;
    uint materialIndex;
    uint reserved;
};

struct ClusterDagQueueItem
{
    uint instanceIndex;
    uint nodeIndex;
    uint materialIndex;
    uint reserved;
};

#if defined(GP_DAG_ENTRY_CLEAR)

[[vk::binding(0)]] RWStructuredBuffer<uint> gOutQueueArgs;

[numthreads(1, 1, 1)]
void clearQueueCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x == 0u)
    {
        gOutQueueArgs[0] = 0u;
        gOutQueueArgs[1] = 1u;
        gOutQueueArgs[2] = 1u;
        gOutQueueArgs[3] = 0u;
    }
}

#elif defined(GP_DAG_ENTRY_SEED)

float4x4 uViewProj;
float4x4 uHzbViewProj;
float4 uFrustumPlanes[6];
float4 uCameraPosition;
float4 uViewportSize;
float4 uLodParams;
uint4 uQueueLimits;
uint4 uCullFlags;

[[vk::binding(1)]] StructuredBuffer<ClusterDagInstanceRecord> gDagInstances;
[[vk::binding(2)]] RWStructuredBuffer<ClusterDagQueueItem> gOutQueue;
[[vk::binding(3)]] RWStructuredBuffer<uint> gOutQueueArgs;
[[vk::binding(4)]] RWStructuredBuffer<uint> gNextQueueArgs;
[[vk::binding(5)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(6)]] RWStructuredBuffer<uint> gPass1OccludedNodeArgs;
[[vk::binding(7)]] RWStructuredBuffer<uint> gDagStats;
[[vk::binding(8)]] RWStructuredBuffer<uint> gSwIndirectArgs;

[numthreads(64, 1, 1)]
void seedCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint instanceCount = min(uQueueLimits.y, uQueueLimits.x);
    const bool isPersistentMode = (uQueueLimits.z != 0u);
    if (dtid.x == 0u)
    {
        if (isPersistentMode)
        {
            // Persistent queue state: [0]=readCursor, [1]=writeCursor, [2]=inFlightWork, [3]=itemCount.
            gOutQueueArgs[0] = 0u;
            gOutQueueArgs[1] = instanceCount;
            gOutQueueArgs[2] = instanceCount;
            gOutQueueArgs[3] = instanceCount;
        }
        else
        {
            gOutQueueArgs[0] = (instanceCount + 63u) / 64u;
            gOutQueueArgs[1] = 1u;
            gOutQueueArgs[2] = 1u;
            gOutQueueArgs[3] = instanceCount;
        }

        gNextQueueArgs[0] = 0u;
        gNextQueueArgs[1] = 1u;
        gNextQueueArgs[2] = 1u;
        gNextQueueArgs[3] = 0u;

        gPass1OccludedNodeArgs[0] = 0u;
        gPass1OccludedNodeArgs[1] = isPersistentMode ? 0u : 1u;
        gPass1OccludedNodeArgs[2] = isPersistentMode ? 0u : 1u;
        gPass1OccludedNodeArgs[3] = 0u;

        gClusterIndirectCounts[0] = 0u;
        gClusterIndirectCounts[1] = 1u;
        gClusterIndirectCounts[2] = 1u;
        gClusterIndirectCounts[3] = 0u;
        gClusterIndirectCounts[4] = 1u;
        gClusterIndirectCounts[5] = 1u;

        gSwIndirectArgs[0] = 0u;
        gSwIndirectArgs[1] = 1u;
        gSwIndirectArgs[2] = 1u;
        gSwIndirectArgs[3] = 0u;
        gSwIndirectArgs[4] = 1u;
        gSwIndirectArgs[5] = 1u;

        [unroll]
        for (uint s = 0u; s < 8u; ++s)
        {
            gDagStats[s] = 0u;
        }
    }

    if (dtid.x >= instanceCount)
    {
        return;
    }

    const ClusterDagInstanceRecord rec = gDagInstances[dtid.x];
    ClusterDagQueueItem item;
    item.instanceIndex = rec.instanceIndex;
    item.nodeIndex = rec.rootNodeIndex;
    item.materialIndex = rec.materialIndex;
    item.reserved = (rec.reserved & kQueueSectionMask) | (isPersistentMode ? kQueueReadyBit : 0u);
    gOutQueue[dtid.x] = item;
}

#else

float4x4 uViewProj;
float4x4 uHzbViewProj;
float4 uFrustumPlanes[6];
float4 uCameraPosition;
float4 uViewportSize;
float4 uLodParams;      // x: projScale, y: pixelErrorThreshold.
uint4 uQueueLimits;     // x: maxQueueItems, y: instanceCount.
uint4 uCullFlags;       // x: enableMask, y: hzbMaxMip, z: maxVisibleClusters, w: cullPass (0/1).

[[vk::binding(1)]] Texture2D<float> gHZB;
[[vk::binding(2)]] SamplerState gPointClampSampler;
[[vk::binding(3)]] StructuredBuffer<ClusterDagQueueItem> gInQueue;
[[vk::binding(4)]] StructuredBuffer<uint> gInQueueArgs;
[[vk::binding(5)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(6)]] StructuredBuffer<ClusterHierarchyNode> gClusterNodes;
[[vk::binding(7)]] StructuredBuffer<ClusterGroup> gClusterGroups;
[[vk::binding(8)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(9)]] StructuredBuffer<MeshletBounds> gMeshletBounds;
[[vk::binding(10)]] StructuredBuffer<uint> gClusterSourceGroups;
#if defined(GP_DAG_ENTRY_PERSISTENT)
[[vk::binding(11)]] globallycoherent RWStructuredBuffer<ClusterDagQueueItem> gOutQueue;
[[vk::binding(12)]] globallycoherent RWStructuredBuffer<uint> gOutQueueArgs;
#else
[[vk::binding(11)]] RWStructuredBuffer<ClusterDagQueueItem> gOutQueue;
[[vk::binding(12)]] RWStructuredBuffer<uint> gOutQueueArgs;
#endif
[[vk::binding(13)]] RWStructuredBuffer<ClusterDagQueueItem> gPass1OccludedNodes;
[[vk::binding(14)]] RWStructuredBuffer<uint> gPass1OccludedNodeArgs;
[[vk::binding(15)]] RWStructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(16)]] RWStructuredBuffer<DrawIndirectArgs> gClusterIndirectArgs;
[[vk::binding(17)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(18)]] RWStructuredBuffer<uint> gDagStats;
[[vk::binding(19)]] RWStructuredBuffer<uint> gSwClusterIndices;
[[vk::binding(20)]] RWStructuredBuffer<uint> gSwIndirectArgs;
[[vk::binding(21)]] RWStructuredBuffer<DrawIndirectArgs> gDisoccludedClusterArgs;
[[vk::binding(22)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(23)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;
[[vk::binding(24)]] RWByteAddressBuffer gPageFeedbackRing;
[[vk::binding(25)]] RWStructuredBuffer<uint> gDisoccludedSwClusterIndices;

bool isVirtualPageResident(uint virtualPageId)
{
    if (virtualPageId == GP_CLUSTER_PAGE_INVALID_INDEX)
    {
        return true;
    }
    const PageResidencyEntry res = gPageResidencyTable[virtualPageId];
    return (res.physicalSlot != GP_PAGE_RESIDENCY_INVALID_SLOT) &&
           ((res.flags & GP_PAGE_RESIDENCY_FLAG_RESIDENT) != 0u);
}

void emitPageFeedback(uint virtualPageId, uint lodLevel, float projectedError)
{
    if (virtualPageId == GP_CLUSTER_PAGE_INVALID_INDEX)
    {
        return;
    }
    const uint capacity = gPageFeedbackRing.Load(4u);
    if (capacity == 0u)
    {
        return;
    }
    uint slot = 0u;
    gPageFeedbackRing.InterlockedAdd(0u, 1u, slot);
    if (slot < capacity)
    {
        const uint priority = (lodLevel + 1u) * 1000u + uint(clamp(projectedError, 0.0f, 999.0f));
        const uint entryByteOffset = 16u + slot * 8u;
        gPageFeedbackRing.Store2(entryByteOffset, uint2(virtualPageId, priority));
    }
    else
    {
        uint ignored = 0u;
        gPageFeedbackRing.InterlockedAdd(8u, 1u, ignored);
    }
}

float getTransformMaxScale(PackedTransform3x4 worldFromLocal)
{
    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);
    return max(length(col0), max(length(col1), length(col2)));
}

float evaluateWorldProjectedError(
    PackedTransform3x4 worldFromLocal, float maxScale, float3 localCenter, float localRadius, float localError
)
{
    const float3 worldCenter = transformPoint(worldFromLocal, localCenter);
    const float worldRadius = localRadius * maxScale;
    const float distToCenter = length(worldCenter - uCameraPosition.xyz);
    const float distToSurface = max(distToCenter - worldRadius, 0.0f);
    const float worldError = (localError >= 3.4e38f) ? localError : (localError * maxScale);
    return computeProjectedClusterError(worldError, distToSurface, uLodParams.x);
}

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
    PackedTransform3x4 worldFromLocal, float3 worldCenter, float worldRadius, float3 localConeAxis, float coneCutoff
)
{
    if (coneCutoff >= 0.9999f)
    {
        return false;
    }

    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);
    const float det = dot(col0, cross(col1, col2));
    if (det <= 1.0e-6f)
    {
        return false;
    }

    const float3 transformedAxis =
        cross(col1, col2) * localConeAxis.x + cross(col2, col0) * localConeAxis.y + cross(col0, col1) * localConeAxis.z;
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
    return any(floor(maxPx - 0.5f) < ceil(minPx - 0.5f));
}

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

bool isSphereOccludedByHZB(float3 center, float radius)
{
    float2 minNDC = float2(1.0e9f, 1.0e9f);
    float2 maxNDC = float2(-1.0e9f, -1.0e9f);
    float maxNDCZ = 0.0f;

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 offset = float3(
            (corner & 1u) != 0u ? radius : -radius,
            (corner & 2u) != 0u ? radius : -radius,
            (corner & 4u) != 0u ? radius : -radius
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

void enqueueNodeItem(ClusterDagQueueItem item)
{
    uint slot = 0u;
    InterlockedAdd(gOutQueueArgs[3], 1u, slot);
    if (slot < uQueueLimits.x)
    {
        gOutQueue[slot] = item;
        const uint neededGroups = (slot + 64u) / 64u;
        uint ignored = 0u;
        InterlockedMax(gOutQueueArgs[0], neededGroups, ignored);
    }
}

void enqueuePass1OccludedNode(ClusterDagQueueItem item)
{
    uint slot = 0u;
    if (uQueueLimits.z != 0u)
    {
        InterlockedAdd(gPass1OccludedNodeArgs[1], 1u, slot);
        if (slot < uQueueLimits.x)
        {
            item.reserved = (item.reserved & kQueueSectionMask) | kQueueReadyBit;
            gPass1OccludedNodes[slot] = item;
            uint ignored = 0u;
            InterlockedAdd(gPass1OccludedNodeArgs[2], 1u, ignored);
            InterlockedAdd(gPass1OccludedNodeArgs[3], 1u, ignored);
        }
    }
    else
    {
        InterlockedAdd(gPass1OccludedNodeArgs[3], 1u, slot);
        if (slot < uQueueLimits.x)
        {
            gPass1OccludedNodes[slot] = item;
            const uint neededGroups = (slot + 64u) / 64u;
            uint ignored = 0u;
            InterlockedMax(gPass1OccludedNodeArgs[0], neededGroups, ignored);
        }
    }
}

void emitVisibleCluster(
    uint instanceIndex,
    uint clusterIndex,
    uint materialIndex,
    uint meshletFlags,
    uint lodLevel,
    uint triangleCount,
    bool isSwRaster
)
{
    const bool splitSwOnly = ((uCullFlags.x & kCullFlagSplitSwRaster) != 0u) && isSwRaster;
    const uint packedFlags = meshletFlags | (isSwRaster ? kVisibleClusterFlagSwRaster : 0u) |
                             ((lodLevel & kVisibleClusterLodMask) << kVisibleClusterLodShift);

    uint outSlot = 0u;
    InterlockedAdd(gDagStats[kStatClustersSelected], 1u, outSlot);
    if (outSlot >= uCullFlags.z)
    {
        return;
    }

    VisibleCluster vc;
    vc.instanceIndex = instanceIndex;
    vc.meshletIndex = clusterIndex;
    vc.materialIndex = materialIndex;
    vc.flags = packedFlags;
    gVisibleClusters[outSlot] = vc;

    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatVisibleTriangles], triangleCount, ignored);

    if (isSwRaster)
    {
        uint swSlot = 0u;
        if (uCullFlags.w != 0u)
        {
            InterlockedAdd(gSwIndirectArgs[3u], 1u, swSlot);
            if (swSlot < uCullFlags.z)
            {
                gDisoccludedSwClusterIndices[swSlot] = outSlot;
            }
        }
        else
        {
            InterlockedAdd(gSwIndirectArgs[0u], 1u, swSlot);
            if (swSlot < uCullFlags.z)
            {
                gSwClusterIndices[swSlot] = outSlot;
            }
        }
    }

    if (!splitSwOnly)
    {
        DrawIndirectArgs drawArgs;
        drawArgs.vertexCountPerInstance = triangleCount * 3u;
        drawArgs.instanceCount = 1u;
        drawArgs.startVertexLocation = 0u;
        drawArgs.startInstanceLocation = outSlot;

        uint hwSlot = 0u;
        InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotVisible], 1u, hwSlot);
        if (hwSlot < uCullFlags.z)
        {
            gClusterIndirectArgs[hwSlot] = drawArgs;
        }

        if (uCullFlags.w != 0u)
        {
            uint disSlot = 0u;
            InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotDisoccluded], 1u, disSlot);
            if (disSlot < uCullFlags.z)
            {
                gDisoccludedClusterArgs[disSlot] = drawArgs;
            }
        }
    }
}

void processDagNodeItem(ClusterDagQueueItem item)
{
    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatNodesVisited], 1u, ignored);

    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[item.instanceIndex];
    const float maxScale = getTransformMaxScale(worldFromLocal);
    const ClusterHierarchyNode node = gClusterNodes[item.nodeIndex];

    const float3 nodeWorldCenter = transformPoint(worldFromLocal, node.boundsCenter);
    const float nodeWorldRadius = node.boundsRadius * maxScale;
    const float pixelThreshold = uLodParams.y;
    const uint enableMask = uCullFlags.x;

    // 1. Node-level conservative LOD pruning: if even `maxParentError` projects <= threshold, a coarser ancestor won.
    const float maxProjParentErr = evaluateWorldProjectedError(
        worldFromLocal, maxScale, node.boundsCenter, node.boundsRadius, node.maxParentError
    );
    if (maxProjParentErr <= pixelThreshold)
    {
        InterlockedAdd(gDagStats[kStatNodesPrunedByError], 1u, ignored);
        return;
    }

    // 2. Node-level Frustum culling.
    if ((enableMask & kCullFlagFrustum) != 0u && !isSphereInFrustum(nodeWorldCenter, nodeWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatNodesFrustumCulled], 1u, ignored);
        return;
    }

    // 3. Node-level Two-Pass Reverse-Z Hi-Z occlusion culling.
    if ((enableMask & kCullFlagHZB) != 0u && isSphereOccludedByHZB(nodeWorldCenter, nodeWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatNodesHzbCulled], 1u, ignored);
        if (uCullFlags.w == 0u)
        {
            enqueuePass1OccludedNode(item);
        }
        return;
    }

    const uint childCount = getClusterNodeChildCount(node);
    const uint nodeFlags = getClusterNodeFlags(node);

    // Internal BVH node: enqueue all child nodes.
    if ((nodeFlags & GP_CLUSTER_NODE_FLAG_LEAF) == 0u)
    {
        const uint sectionCount = item.reserved & kQueueSectionMask;
#if defined(GP_DAG_ENTRY_PERSISTENT)
        // Persistent mode: increment `inFlightWork` BEFORE advancing `writeCursor` so `inFlightWork` can never
        // prematurely reach zero while child slots are being populated.
        InterlockedAdd(gOutQueueArgs[2], childCount, ignored);
        uint dstBase = 0u;
        InterlockedAdd(gOutQueueArgs[1], childCount, dstBase);
        uint validCount = 0u;
        if (dstBase < uQueueLimits.x)
        {
            validCount = min(childCount, uQueueLimits.x - dstBase);
        }
        if (validCount < childCount)
        {
            InterlockedAdd(gOutQueueArgs[2], 0u - (childCount - validCount), ignored);
        }
        if (validCount > 0u)
        {
            for (uint k = 0u; k < validCount; ++k)
            {
                ClusterDagQueueItem childItem;
                childItem.instanceIndex = item.instanceIndex;
                childItem.nodeIndex = node.childOffset + k;
                childItem.materialIndex = item.materialIndex;
                childItem.reserved = sectionCount;
                gOutQueue[dstBase + k] = childItem;
            }
            DeviceMemoryBarrier();
            for (uint k = 0u; k < validCount; ++k)
            {
                uint prevReady = 0u;
                InterlockedExchange(gOutQueue[dstBase + k].reserved, sectionCount | kQueueReadyBit, prevReady);
            }
        }
#else
        for (uint k = 0u; k < childCount; ++k)
        {
            ClusterDagQueueItem childItem;
            childItem.instanceIndex = item.instanceIndex;
            childItem.nodeIndex = node.childOffset + k;
            childItem.materialIndex = item.materialIndex;
            childItem.reserved = sectionCount;
            enqueueNodeItem(childItem);
        }
#endif
        return;
    }

    // Leaf BVH node: evaluate each `ClusterGroup` and emit clusters matching the exact crack-free LOD cut predicate.
    for (uint g = 0u; g < childCount; ++g)
    {
        const ClusterGroup group = gClusterGroups[node.childOffset + g];
        InterlockedAdd(gDagStats[kStatGroupsEvaluated], 1u, ignored);

        const float projParentErr = evaluateWorldProjectedError(
            worldFromLocal, maxScale, group.parentBoundsCenter, group.parentBoundsRadius, group.parentError
        );
        if (projParentErr <= pixelThreshold)
        {
            continue;
        }

        const uint groupClusterCount = getClusterGroupCount(group);
        const uint groupLodLevel = getClusterGroupLodLevel(group);
        const bool pageStreamingEnabled = (enableMask & kCullFlagPageStreaming) != 0u;
        for (uint c = 0u; c < groupClusterCount; ++c)
        {
            const uint clusterIdx = group.firstCluster + c;
            const uint srcGroupIdx = gClusterSourceGroups[clusterIdx];
            float projSelfErr = 0.0f;
            bool forceParentFallback = false;
            if (srcGroupIdx != kDagLeafSourceGroup)
            {
                const ClusterGroup srcGroup = gClusterGroups[srcGroupIdx];
                projSelfErr = evaluateWorldProjectedError(
                    worldFromLocal, maxScale, srcGroup.parentBoundsCenter, srcGroup.parentBoundsRadius,
                    srcGroup.parentError
                );

                // NG-304: If the child group wants to refine (`projSelfErr > pixelThreshold`) but any child cluster's
                // streaming page is not yet resident, request the missing page(s) and render this resident parent
                // cluster instead (crack-free, zero popping, terminates at pinned Root Page 0).
                if (pageStreamingEnabled && projSelfErr > pixelThreshold)
                {
                    const uint childCountInGroup = getClusterGroupCount(srcGroup);
                    const uint childLodLevel = getClusterGroupLodLevel(srcGroup);
                    for (uint cc = 0u; cc < childCountInGroup; ++cc)
                    {
                        const ClusterPageFixupEntry childFixup = gClusterPageFixups[srcGroup.firstCluster + cc];
                        if (!isVirtualPageResident(childFixup.pageIndex))
                        {
                            emitPageFeedback(childFixup.pageIndex, childLodLevel, projSelfErr);
                            forceParentFallback = true;
                        }
                    }
                }
            }

            if (projSelfErr > pixelThreshold && !forceParentFallback)
            {
                continue;
            }

            // If this cluster's own page is non-resident, emit a feedback request and let its resident parent render.
            bool isPagedCluster = false;
            if (pageStreamingEnabled)
            {
                const ClusterPageFixupEntry selfFixup = gClusterPageFixups[clusterIdx];
                if (selfFixup.pageIndex != GP_CLUSTER_PAGE_INVALID_INDEX)
                {
                    if (!isVirtualPageResident(selfFixup.pageIndex))
                    {
                        emitPageFeedback(selfFixup.pageIndex, groupLodLevel, projParentErr);
                        continue;
                    }
                    isPagedCluster = true;
                }
            }

            // Cluster belongs to the exact crack-free LOD cut! Apply per-cluster frustum, cone, subpixel, and Hi-Z.
            const Meshlet meshlet = gMeshlets[clusterIdx];
            const MeshletBounds mb = gMeshletBounds[clusterIdx];
            const float3 cWorldCenter = transformPoint(worldFromLocal, mb.center);
            const float cWorldRadius = mb.radius * maxScale;
            const uint meshletFlags = getMeshletFlags(meshlet);

            if ((enableMask & kCullFlagFrustum) != 0u && !isSphereInFrustum(cWorldCenter, cWorldRadius))
            {
                InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
                continue;
            }
            if ((enableMask & kCullFlagNormalCone) != 0u && (meshletFlags & GP_MESHLET_FLAG_DOUBLE_SIDED) == 0u &&
                isConeBackfacing(worldFromLocal, cWorldCenter, cWorldRadius, mb.coneAxis, mb.coneCutoff))
            {
                InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
                continue;
            }
            if ((enableMask & kCullFlagSubpixel) != 0u && isSphereSubpixel(cWorldCenter, cWorldRadius))
            {
                InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
                continue;
            }
            if ((enableMask & kCullFlagHZB) != 0u && uCullFlags.w != 0u &&
                isSphereOccludedByHZB(cWorldCenter, cWorldRadius))
            {
                InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
                continue;
            }

            const uint triCount = getMeshletTriangleCount(meshlet);
            const uint emitFlags = meshletFlags | (isPagedCluster ? kVisibleClusterFlagPaged : 0u);
            const bool isSwRaster =
                isClusterSwRasterCandidate(cWorldCenter, cWorldRadius, triCount, meshletFlags);
            const uint sectionCount = max(item.reserved & kQueueSectionMask, 1u);
            const uint sectionOffset = min(meshlet.materialSlot, sectionCount - 1u);
            const uint drawInstanceIndex = item.instanceIndex + sectionOffset;
            emitVisibleCluster(
                drawInstanceIndex,
                clusterIdx,
                item.materialIndex + sectionOffset,
                emitFlags,
                groupLodLevel,
                triCount,
                isSwRaster
            );
        }
    }
}

#if defined(GP_DAG_ENTRY_PERSISTENT)

groupshared uint sBatchBase;
groupshared uint sBatchCount;
groupshared uint sDone;

[numthreads(64, 1, 1)]
void persistentTraverseCS(uint3 gtid : SV_GroupThreadID)
{
    for (uint iter = 0u; iter < 65536u; ++iter)
    {
        if (gtid.x == 0u)
        {
            sBatchCount = 0u;
            sDone = 0u;

            uint inFlight = 0u;
            InterlockedOr(gOutQueueArgs[2], 0u, inFlight);
            if (inFlight == 0u)
            {
                sDone = 1u;
            }
            else
            {
                uint readPos = 0u;
                uint writePosRaw = 0u;
                InterlockedOr(gOutQueueArgs[0], 0u, readPos);
                InterlockedOr(gOutQueueArgs[1], 0u, writePosRaw);
                const uint writePos = min(writePosRaw, uQueueLimits.x);
                if (readPos < writePos)
                {
                    const uint claim = min(64u, writePos - readPos);
                    uint prevRead = 0u;
                    InterlockedCompareExchange(gOutQueueArgs[0], readPos, readPos + claim, prevRead);
                    if (prevRead == readPos)
                    {
                        sBatchBase = readPos;
                        sBatchCount = claim;
                    }
                }
            }
        }

        GroupMemoryBarrierWithGroupSync();
        if (sDone != 0u)
        {
            break;
        }

        if (gtid.x < sBatchCount)
        {
            const uint slot = sBatchBase + gtid.x;
            // Wait for producer ready-bit publication before reading the queue slot.
            uint ready = 0u;
            for (uint spin = 0u; spin < 65536u; ++spin)
            {
                InterlockedOr(gOutQueue[slot].reserved, 0u, ready);
                if ((ready & kQueueReadyBit) != 0u)
                {
                    break;
                }
                DeviceMemoryBarrier();
            }
            ClusterDagQueueItem item = gOutQueue[slot];
            item.reserved = ready & kQueueSectionMask;
            uint cleared = 0u;
            InterlockedExchange(gOutQueue[slot].reserved, 0u, cleared);

            if ((ready & kQueueReadyBit) != 0u)
            {
                processDagNodeItem(item);
            }

            // Decrement `inFlightWork` AFTER enqueueing any child nodes so it never hits 0 prematurely.
            uint prevInFlight = 0u;
            InterlockedAdd(gOutQueueArgs[2], 0xFFFFFFFFu, prevInFlight);
        }

        GroupMemoryBarrierWithGroupSync();
    }
}

#else

[numthreads(64, 1, 1)]
void traverseNodeCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint itemCount = min(gInQueueArgs[3], uQueueLimits.x);
    if (dtid.x >= itemCount)
    {
        return;
    }

    processDagNodeItem(gInQueue[dtid.x]);
}

#endif

#endif
