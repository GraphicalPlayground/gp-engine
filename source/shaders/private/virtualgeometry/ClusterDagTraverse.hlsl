// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Cluster DAG traversal pass (RND-1004): level-batched BFS over the `ClusterHierarchyNode` BVH of every DAG
// instance, applying Two-Pass Reverse-Z Hi-Z culling at both BVH node and cluster granularity, and selecting the
// exact crack-free LOD cut where `projectedClusterError <= threshold && projectedParentError > threshold`.
// With page streaming on, the cut is clamped to fully resident groups and every wanted child group requests its page
// range (`PageRequests.hlsli`).
//
// Entry points:
//   - `seedCS`         : publishes the instance list's dispatch args and resets the per-pass counters.
//   - `traverseNodeCS` : one 64-lane group per input node walks `kDagLevelsPerDispatch` BVH levels in groupshared
//                        memory, emits the cut clusters it reaches into `gVisibleClusters` + `gClusterIndirectArgs`
//                        (same format as `ClusterCull.hlsl`), and spills the remaining frontier into a bounded queue
//                        (`ClusterDagQueue.hlsli`) that the next dispatch consumes indirectly.
//
// Bounded memory, no holes: a node the queue cannot hold (or the frontier of the last dispatch) is replaced by its
// instance's root group, which always lives in the resident root page. The instance loses LOD, never surface.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/PageRequests.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/ClusterDagQueue.hlsli"

static const uint kDagLeafSourceGroup = 0xFFFFFFFFu;
static const uint kClusterCountSlotVisible = 0u;
static const uint kClusterCountSlotDisoccluded = 3u;
static const uint kInstanceSectionCountMask = 0xFFFFu;
static const uint kDagMaxRootWalkDepth = 32u;   // Bounds the root-group walk on a malformed BVH.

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
static const uint kStatPageRequests = 8u;
static const uint kStatPageDedupHits = 9u;
static const uint kStatPageRingOverflows = 10u;
static const uint kStatNodeQueueWriteTotal = 11u;
static const uint kStatNodeQueueStored = 12u;
static const uint kStatVisibleClustersDropped = 13u;
static const uint kStatCount = 14u;   // Mirrors `kClusterDagStatsCounterCount`.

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
    uint reserved;   // Low 16 bits: section count.
};

#if defined(GP_DAG_ENTRY_SEED)

float4x4 uViewProj;
float4x4 uHzbViewProj;
float4 uFrustumPlanes[6];
float4 uCameraPosition;
float4 uViewportSize;
float4 uLodParams;
uint4 uQueueLimits;
uint4 uCullFlags;

[[vk::binding(1)]] RWStructuredBuffer<uint> gDagInstanceArgs;
[[vk::binding(2)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(3)]] RWStructuredBuffer<uint> gPass1OccludedNodeArgs;
[[vk::binding(4)]] RWStructuredBuffer<uint> gDagStats;
[[vk::binding(5)]] RWStructuredBuffer<uint> gSwIndirectArgs;

// The instance list is the first traversal input: its args are published here, like any queue's args are published
// by the dispatch that fills it.
[numthreads(1, 1, 1)]
void seedCS()
{
    writeDagQueueArgs(gDagInstanceArgs, uQueueLimits.y);
    clearDagQueueArgs(gPass1OccludedNodeArgs);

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
    for (uint s = 0u; s < kStatCount; ++s)
    {
        gDagStats[s] = 0u;
    }
}

#else

float4x4 uViewProj;
float4x4 uHzbViewProj;
float4 uFrustumPlanes[6];
float4 uCameraPosition;
float4 uViewportSize;
float4 uLodParams;      // x: projScale, y: pixelErrorThreshold.
uint4 uQueueLimits;     // x: maxQueueItems, y: instanceCount, z: `kDagDispatchFlag*` bits.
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
[[vk::binding(11)]] RWStructuredBuffer<ClusterDagQueueItem> gOutQueue;
[[vk::binding(12)]] RWStructuredBuffer<uint> gOutQueueArgs;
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
[[vk::binding(26)]] StructuredBuffer<ClusterDagInstanceRecord> gDagInstances;

// Per-group state of one input node's walk (one 64-lane group owns one input node at a time).
groupshared uint sFrontier[2][kDagFrontierCapacity];   // Ping-pong node indices of the current and next level.
groupshared uint sFrontierCount[2];                     // Append cursors; may run past capacity (clamped on read).
groupshared uint sNeedsRootFallback;                    // Set when part of the subtree cannot be traversed.
groupshared uint sQueueWriteTotal;                      // Queue appends attempted by this group (flushed once).
groupshared uint sQueueStored;                          // Queue appends stored by this group (flushed once).

/// Everything the traversal needs about one DAG instance, loaded once per input node.
struct DagInstanceContext
{
    uint instanceIndex;   // GPU Scene slot of section 0.
    uint materialIndex;   // Material of section 0.
    uint sectionCount;    // At least 1.
    uint rootNodeIndex;   // BVH root, start of the root-group walk.
    PackedTransform3x4 worldFromLocal;
    float maxScale;
};

/// Adds one `requestPageRange` result to the stats counters (skips the atomics when nothing was requested).
void recordPageRequestCounts(PageRequestCounts counts)
{
    if (counts.requests == 0u)
    {
        return;
    }
    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatPageRequests], counts.requests, ignored);
    if (counts.dedupHits != 0u)
    {
        InterlockedAdd(gDagStats[kStatPageDedupHits], counts.dedupHits, ignored);
    }
    if (counts.ringOverflows != 0u)
    {
        InterlockedAdd(gDagStats[kStatPageRingOverflows], counts.ringOverflows, ignored);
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

DagInstanceContext loadDagInstanceContext(uint dagInstanceIndex)
{
    const ClusterDagInstanceRecord record = gDagInstances[dagInstanceIndex];
    DagInstanceContext ctx;
    ctx.instanceIndex = record.instanceIndex;
    ctx.materialIndex = record.materialIndex;
    ctx.sectionCount = max(record.reserved & kInstanceSectionCountMask, 1u);
    ctx.rootNodeIndex = record.rootNodeIndex;
    ctx.worldFromLocal = gWorldFromLocal[record.instanceIndex];
    ctx.maxScale = getTransformMaxScale(ctx.worldFromLocal);
    return ctx;
}

/// Returns the instance's root group: the cooker packs groups in BVH order and pushes the root group last, so it is
/// the last group of the last leaf reached by always taking the last child.
uint findDagRootGroup(uint rootNodeIndex)
{
    uint nodeIndex = rootNodeIndex;
    for (uint depth = 0u; depth < kDagMaxRootWalkDepth; ++depth)
    {
        const ClusterHierarchyNode node = gClusterNodes[nodeIndex];
        const uint lastChild = node.childOffset + max(getClusterNodeChildCount(node), 1u) - 1u;
        if ((getClusterNodeFlags(node) & GP_CLUSTER_NODE_FLAG_LEAF) != 0u)
        {
            return lastChild;
        }
        nodeIndex = lastChild;
    }
    return 0u;
}

/// Appends `count` consecutive nodes of one instance to a bounded queue; returns true when all of them were stored.
bool appendDagNodes(
    RWStructuredBuffer<ClusterDagQueueItem> queue,
    RWStructuredBuffer<uint> queueArgs,
    uint dagInstanceIndex,
    uint firstNode,
    uint count
)
{
    uint base = 0u;
    const uint stored = reserveDagQueueSlots(queueArgs, count, uQueueLimits.x, base);
    for (uint k = 0u; k < stored; ++k)
    {
        queue[base + k] = makeDagQueueItem(dagInstanceIndex, firstNode + k);
    }

    uint ignored = 0u;
    InterlockedAdd(sQueueWriteTotal, count, ignored);
    InterlockedAdd(sQueueStored, stored, ignored);
    return stored == count;
}

/// Hands nodes to the next dispatch. Nodes nobody will read (last dispatch or full queue) are covered by the root group.
void spillDagNodes(uint dagInstanceIndex, uint firstNode, uint count, bool isLastDispatch)
{
    if (isLastDispatch || !appendDagNodes(gOutQueue, gOutQueueArgs, dagInstanceIndex, firstNode, count))
    {
        sNeedsRootFallback = 1u;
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
        // Only this check can fail: the HW, SW and disoccluded lists hold at most as many entries as this one.
        uint ignoredDrop = 0u;
        InterlockedAdd(gDagStats[kStatVisibleClustersDropped], 1u, ignoredDrop);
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

/// Applies the per-cluster frustum, cone, subpixel and pass-2 Hi-Z tests to one selected cluster and emits survivors.
void cullAndEmitCluster(DagInstanceContext ctx, uint clusterIdx, uint lodLevel)
{
    const uint enableMask = uCullFlags.x;
    uint ignored = 0u;

    bool isPagedCluster = false;
    if ((enableMask & kCullFlagPageStreaming) != 0u)
    {
        isPagedCluster = gClusterPageFixups[clusterIdx].pageIndex != GP_CLUSTER_PAGE_INVALID_INDEX;
    }

    const Meshlet meshlet = gMeshlets[clusterIdx];
    const MeshletBounds mb = gMeshletBounds[clusterIdx];
    const float3 cWorldCenter = transformPoint(ctx.worldFromLocal, mb.center);
    const float cWorldRadius = mb.radius * ctx.maxScale;
    const uint meshletFlags = getMeshletFlags(meshlet);

    if ((enableMask & kCullFlagFrustum) != 0u && !isSphereInFrustum(cWorldCenter, cWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }
    if ((enableMask & kCullFlagNormalCone) != 0u && (meshletFlags & GP_MESHLET_FLAG_DOUBLE_SIDED) == 0u &&
        isConeBackfacing(ctx.worldFromLocal, cWorldCenter, cWorldRadius, mb.coneAxis, mb.coneCutoff))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }
    if ((enableMask & kCullFlagSubpixel) != 0u && isSphereSubpixel(cWorldCenter, cWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }
    if ((enableMask & kCullFlagHZB) != 0u && uCullFlags.w != 0u && isSphereOccludedByHZB(cWorldCenter, cWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }

    const uint triCount = getMeshletTriangleCount(meshlet);
    const uint emitFlags = meshletFlags | (isPagedCluster ? kVisibleClusterFlagPaged : 0u);
    const bool isSwRaster = isClusterSwRasterCandidate(cWorldCenter, cWorldRadius, triCount, meshletFlags);
    const uint sectionOffset = min(meshlet.materialSlot, ctx.sectionCount - 1u);
    emitVisibleCluster(
        ctx.instanceIndex + sectionOffset,
        clusterIdx,
        ctx.materialIndex + sectionOffset,
        emitFlags,
        lodLevel,
        triCount,
        isSwRaster
    );
}

/// Emits the clusters of one leaf-node group that belong to the crack-free LOD cut.
void emitGroupCut(DagInstanceContext ctx, uint groupIndex)
{
    const float pixelThreshold = uLodParams.y;
    const bool pageStreamingEnabled = (uCullFlags.x & kCullFlagPageStreaming) != 0u;
    const ClusterGroup group = gClusterGroups[groupIndex];
    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatGroupsEvaluated], 1u, ignored);

    const float projParentErr = evaluateWorldProjectedError(
        ctx.worldFromLocal, ctx.maxScale, group.parentBoundsCenter, group.parentBoundsRadius, group.parentError
    );
    if (projParentErr <= pixelThreshold)
    {
        return;
    }

    // Group-loaded test: a group draws only when all its parts are resident. Otherwise the parent clusters draw in its
    // place (they run the same test on this group below), down to the always-resident root page.
    if (pageStreamingEnabled &&
        !isPageRangeResident(gPageResidencyTable, getClusterGroupPageRange(gClusterPageFixups, group)))
    {
        return;
    }

    const uint groupClusterCount = getClusterGroupCount(group);
    const uint groupLodLevel = getClusterGroupLodLevel(group);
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
                ctx.worldFromLocal,
                ctx.maxScale,
                srcGroup.parentBoundsCenter,
                srcGroup.parentBoundsRadius,
                srcGroup.parentError
            );

            // The cluster wants its children: request the child group's whole page range, resident or not (the CPU
            // keeps resident pages warm and fetches the rest). Until every part is resident, draw this cluster.
            if (pageStreamingEnabled && projSelfErr > pixelThreshold)
            {
                const PageRange childRange = getClusterGroupPageRange(gClusterPageFixups, srcGroup);
                recordPageRequestCounts(requestPageRange(
                    gPageFeedbackRing, childRange, computePageRequestPriority(projSelfErr, pixelThreshold)
                ));
                forceParentFallback = !isPageRangeResident(gPageResidencyTable, childRange);
            }
        }

        if (projSelfErr > pixelThreshold && !forceParentFallback)
        {
            continue;
        }
        cullAndEmitCluster(ctx, clusterIdx, groupLodLevel);
    }
}

/// Tests one BVH node. A surviving internal node returns its child count (children are contiguous from
/// `outFirstChild`); a surviving leaf emits its groups' cut clusters and returns 0, as does a rejected node.
uint visitDagNode(DagInstanceContext ctx, uint dagInstanceIndex, uint nodeIndex, out uint outFirstChild)
{
    outFirstChild = 0u;
    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatNodesVisited], 1u, ignored);

    const ClusterHierarchyNode node = gClusterNodes[nodeIndex];
    const float3 nodeWorldCenter = transformPoint(ctx.worldFromLocal, node.boundsCenter);
    const float nodeWorldRadius = node.boundsRadius * ctx.maxScale;
    const uint enableMask = uCullFlags.x;

    // 1. Conservative LOD pruning: if even `maxParentError` projects <= threshold, a coarser ancestor won.
    const float maxProjParentErr = evaluateWorldProjectedError(
        ctx.worldFromLocal, ctx.maxScale, node.boundsCenter, node.boundsRadius, node.maxParentError
    );
    if (maxProjParentErr <= uLodParams.y)
    {
        InterlockedAdd(gDagStats[kStatNodesPrunedByError], 1u, ignored);
        return 0u;
    }

    // 2. Frustum culling.
    if ((enableMask & kCullFlagFrustum) != 0u && !isSphereInFrustum(nodeWorldCenter, nodeWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatNodesFrustumCulled], 1u, ignored);
        return 0u;
    }

    // 3. Two-Pass Reverse-Z Hi-Z occlusion: pass 1 hands the node to pass 2, which re-tests it against this frame.
    if ((enableMask & kCullFlagHZB) != 0u && isSphereOccludedByHZB(nodeWorldCenter, nodeWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatNodesHzbCulled], 1u, ignored);
        if (uCullFlags.w == 0u &&
            !appendDagNodes(gPass1OccludedNodes, gPass1OccludedNodeArgs, dagInstanceIndex, nodeIndex, 1u))
        {
            sNeedsRootFallback = 1u;
        }
        return 0u;
    }

    const uint childCount = getClusterNodeChildCount(node);
    if ((getClusterNodeFlags(node) & GP_CLUSTER_NODE_FLAG_LEAF) == 0u)
    {
        outFirstChild = node.childOffset;
        return childCount;
    }

    for (uint g = 0u; g < childCount; ++g)
    {
        emitGroupCut(ctx, node.childOffset + g);
    }
    return 0u;
}

/// Level-batched BFS step. Group `g` walks input node `g` (grid-strided past `kDagMaxDispatchGroupsX`) for
/// `kDagLevelsPerDispatch` levels in groupshared memory, then spills the frontier to `gOutQueue`.
[numthreads(64, 1, 1)]
void traverseNodeCS(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    const uint lane = groupThreadId.x;
    const bool isInstanceInput = (uQueueLimits.z & kDagDispatchFlagInstanceInput) != 0u;
    const bool isLastDispatch = (uQueueLimits.z & kDagDispatchFlagLastDispatch) != 0u;
    const uint inputCapacity = isInstanceInput ? uQueueLimits.y : uQueueLimits.x;
    const uint inputCount = getDagQueueStoredCount(gInQueueArgs[kDagQueueArgsWriteTotal], inputCapacity);

    if (lane == 0u)
    {
        sQueueWriteTotal = 0u;
        sQueueStored = 0u;
    }

    for (uint inputIndex = groupId.x; inputIndex < inputCount; inputIndex += kDagMaxDispatchGroupsX)
    {
        ClusterDagQueueItem item;
        if (isInstanceInput)
        {
            item = makeDagQueueItem(inputIndex, gDagInstances[inputIndex].rootNodeIndex);
        }
        else
        {
            item = gInQueue[inputIndex];
        }
        const DagInstanceContext ctx = loadDagInstanceContext(item.dagInstanceIndex);

        if (lane == 0u)
        {
            sFrontier[0][0] = item.nodeIndex;
            sFrontierCount[0] = 1u;
            sFrontierCount[1] = 0u;
            sNeedsRootFallback = 0u;
        }
        GroupMemoryBarrierWithGroupSync();

        for (uint level = 0u; level < kDagLevelsPerDispatch; ++level)
        {
            const uint cur = level & 1u;
            const uint nxt = cur ^ 1u;
            const bool isLastLevel = (level + 1u) == kDagLevelsPerDispatch;
            if (lane < min(sFrontierCount[cur], kDagFrontierCapacity))
            {
                uint firstChild = 0u;
                const uint childCount = visitDagNode(ctx, item.dagInstanceIndex, sFrontier[cur][lane], firstChild);
                if (childCount != 0u && isLastLevel)
                {
                    spillDagNodes(item.dagInstanceIndex, firstChild, childCount, isLastDispatch);
                }
                else if (childCount != 0u)
                {
                    uint base = 0u;
                    InterlockedAdd(sFrontierCount[nxt], childCount, base);
                    const uint kept = (base < kDagFrontierCapacity) ? min(childCount, kDagFrontierCapacity - base) : 0u;
                    for (uint k = 0u; k < kept; ++k)
                    {
                        sFrontier[nxt][base + k] = firstChild + k;
                    }
                    // Unreachable with the 4-wide BVH (16 nodes at most before the last level); kept for wider BVHs.
                    if (kept < childCount)
                    {
                        spillDagNodes(item.dagInstanceIndex, firstChild + kept, childCount - kept, isLastDispatch);
                    }
                }
            }
            GroupMemoryBarrierWithGroupSync();
            if (lane == 0u)
            {
                sFrontierCount[cur] = 0u;
            }
            GroupMemoryBarrierWithGroupSync();
        }

        // shortcut: the root group is emitted once per input node, so two overflowing input nodes of one instance draw
        // it twice (overdraw, no hole); dedupe per instance with a frame bitmask if the overflow stat shows up in
        // production captures.
        if (sNeedsRootFallback != 0u)
        {
            const ClusterGroup rootGroup = gClusterGroups[findDagRootGroup(ctx.rootNodeIndex)];
            if (lane < getClusterGroupCount(rootGroup))
            {
                cullAndEmitCluster(ctx, rootGroup.firstCluster + lane, getClusterGroupLodLevel(rootGroup));
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (lane == 0u && sQueueWriteTotal != 0u)
    {
        uint ignored = 0u;
        InterlockedAdd(gDagStats[kStatNodeQueueWriteTotal], sQueueWriteTotal, ignored);
        InterlockedAdd(gDagStats[kStatNodeQueueStored], sQueueStored, ignored);
    }
}

#endif
