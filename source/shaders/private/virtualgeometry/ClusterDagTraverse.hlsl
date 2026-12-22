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
//   - `seedCS`                   : publishes the instance list's dispatch args and resets the per-pass counters.
//   - `traverseNodeCS`           : one 64-lane group per input node walks `kDagLevelsPerDispatch` BVH levels in
//                                  groupshared memory, emits the cut clusters it reaches into `gVisibleClusters` +
//                                  `gClusterIndirectArgs` (same format as `ClusterCull.hlsl`), defers Pass-1
//                                  Hi-Z-occluded clusters into `gPass1OccludedClusters`, and spills the remaining
//                                  frontier into a bounded queue (`ClusterDagQueue.hlsli`) that the next dispatch
//                                  consumes indirectly.
//   - `retestOccludedClustersCS` : Pass 2 indirect dispatch (1 thread per Pass-1-occluded cluster) re-testing
//                                  `gInOccludedClusters` against this frame's Pass-1 Hi-Z and emitting disoccluded
//                                  survivors.
//
// Bounded memory, no holes: a node the queue cannot hold (or the frontier of the last dispatch) is replaced by its
// instance's root group, which always lives in the resident root page. The instance loses LOD, never surface.
//
// Multi-view: every queue item carries a view index into `gPackedViews` (`PackedView.hlsli`). The seed publishes one
// root per (instance, view), so the main camera and the shadow cascades share one seed and one set of dispatches.
// Views share the visible-cluster list (the view index rides in its flags); each view owns one slice of the hardware
// draw args and one count slot (`getClusterDagViewCountSlot`).

#include "/Engine/RenderCore/culling/CullingCommon.hlsli"
#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/culling/CullingTypes.hlsli"
#include "/Engine/RenderCore/culling/DrawIndirectArgs.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/RenderCore/scene/PackedView.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/PageRequests.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/ClusterDagQueue.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterArgs.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterClassify.hlsli"
#include "/Engine/Shaders/private/debug/GpuMessaging.hlsli"

static const uint kDagLeafSourceGroup = 0xFFFFFFFFu;
static const uint kClusterCountSlotVisible = 0u;
static const uint kClusterCountSlotDisoccluded = 3u;
static const uint kClusterCountSlotHeader = 6u;   // Mirrors `kClusterCullCountSlotCount`.
static const uint kDagMaxViews = 8u;              // Mirrors `kClusterDagMaxViews`.
static const uint kInstanceSectionCountMask = 0xFFFFu;
static const uint kDagMaxRootWalkDepth = 32u;   // Bounds the root-group walk on a malformed BVH.
static const uint kDagOccludedClusterFlagPaged = 1u << 8u;

static const uint kCullFlagFrustum = 1u << 0u;
static const uint kCullFlagNormalCone = 1u << 1u;
static const uint kCullFlagHZB = 1u << 2u;
static const uint kCullFlagSubpixel = 1u << 3u;
static const uint kCullFlagSplitSwRaster = 1u << 4u;
static const uint kCullFlagPageStreaming = 1u << 5u;

// Pipeline specialization constants (`ClusterDagTraverseDomain` in `ClusterDagPermutations.hpp`).
// Defaults keep an unspecialized compile (e.g. bare reflection) valid with all tests enabled via per-view flags.
[[vk::constant_id(0)]] const uint kSpecCullFrustum = 1u;
[[vk::constant_id(1)]] const uint kSpecCullNormalCone = 1u;
[[vk::constant_id(2)]] const uint kSpecCullHzb = 1u;
[[vk::constant_id(3)]] const uint kSpecCullSubpixel = 1u;
[[vk::constant_id(4)]] const uint kSpecCullSplitSwRaster = 1u;
[[vk::constant_id(5)]] const uint kSpecCullPageStreaming = 1u;
[[vk::constant_id(6)]] const uint kSpecPerViewCullFlags = 1u;
[[vk::constant_id(7)]] const uint kSpecIsPass2 = 0u;

#define kDagIsPass2 (kSpecIsPass2 != 0u)

/// Resolves a cull flag through its specialization constant so disabled tests are stripped at pipeline creation and
/// homogeneous dispatches (`kSpecPerViewCullFlags == 0`) eliminate the runtime `cullFlags` branch completely.
bool isDagCullEnabled(uint specFlag, uint perViewFlags, uint flagBit)
{
    if (specFlag == 0u)
    {
        return false;
    }
    if (kSpecPerViewCullFlags == 0u)
    {
        return true;
    }
    return (perViewFlags & flagBit) != 0u;
}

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

/// Returns the `gClusterIndirectCounts` slot of view `viewIndex`'s hardware draw count. View 0 keeps the single-view
/// slot; later views follow the header. Mirrors `getClusterDagViewCountSlot` in `ClusterDagViews.hpp`.
uint getClusterDagViewCountSlot(uint viewIndex)
{
    return (viewIndex == 0u) ? kClusterCountSlotVisible : (kClusterCountSlotHeader + viewIndex - 1u);
}

uint4 uQueueLimits;    // x: maxQueueItems, y: instanceCount, z: `kDagDispatchFlag*` bits, w: viewCount.
uint4 uOutputLimits;   // x: visible-list capacity (all views), y: draws per view, z: cullPass (0/1), w: maxOccludedClusters.

#if defined(GP_DAG_ENTRY_SEED)

[[vk::binding(1)]] RWStructuredBuffer<uint> gDagInstanceArgs;
[[vk::binding(2)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(3)]] RWStructuredBuffer<uint> gPass1OccludedNodeArgs;
[[vk::binding(4)]] RWStructuredBuffer<uint> gDagStats;
[[vk::binding(5)]] RWStructuredBuffer<uint> gSwIndirectArgs;
[[vk::binding(6)]] RWStructuredBuffer<uint> gPass1OccludedClusterArgs;

// The instance list is the first traversal input: its args are published here, like any queue's args are published
// by the dispatch that fills it. With `uQueueLimits.y == 0` they start empty and `ClusterDagSeedCull.hlsl` appends the
// spatial-hash survivors.
[numthreads(1, 1, 1)]
void seedCS()
{
    writeDagQueueArgs(gDagInstanceArgs, uQueueLimits.y * uQueueLimits.w);
    clearDagQueueArgs(gPass1OccludedNodeArgs);
    clearDagQueueArgs(gPass1OccludedClusterArgs);

    gClusterIndirectCounts[0] = 0u;
    gClusterIndirectCounts[1] = 1u;
    gClusterIndirectCounts[2] = 1u;
    gClusterIndirectCounts[3] = 0u;
    gClusterIndirectCounts[4] = 1u;
    gClusterIndirectCounts[5] = 1u;
    [unroll]
    for (uint v = 1u; v < kDagMaxViews; ++v)
    {
        gClusterIndirectCounts[getClusterDagViewCountSlot(v)] = 0u;
    }

    resetSwRasterArgs(gSwIndirectArgs, 0u);
    resetSwRasterArgs(gSwIndirectArgs, kSwRasterArgsPass2Offset);

    [unroll]
    for (uint s = 0u; s < kStatCount; ++s)
    {
        gDagStats[s] = 0u;
    }
}

#else

#if defined(GP_DAG_ENTRY_RETEST_CLUSTERS)

[[vk::binding(1)]] Texture2D<float> gHZB;
[[vk::binding(2)]] SamplerState gPointClampSampler;
[[vk::binding(3)]] StructuredBuffer<ClusterDagOccludedCluster> gInOccludedClusters;
[[vk::binding(4)]] StructuredBuffer<uint> gInOccludedClusterArgs;
[[vk::binding(5)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(6)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(7)]] StructuredBuffer<MeshletBounds> gMeshletBounds;
[[vk::binding(8)]] StructuredBuffer<ClusterDagInstanceRecord> gDagInstances;
[[vk::binding(9)]] StructuredBuffer<PackedView> gPackedViews;
[[vk::binding(10)]] RWStructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(11)]] RWStructuredBuffer<DrawIndirectArgs> gClusterIndirectArgs;
[[vk::binding(12)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(13)]] RWStructuredBuffer<uint> gDagStats;
[[vk::binding(14)]] RWStructuredBuffer<uint> gSwClusterIndices;
[[vk::binding(15)]] RWStructuredBuffer<uint> gSwIndirectArgs;
[[vk::binding(16)]] RWStructuredBuffer<DrawIndirectArgs> gDisoccludedClusterArgs;
[[vk::binding(17)]] RWStructuredBuffer<uint> gDisoccludedSwClusterIndices;
[[vk::binding(18)]] RWStructuredBuffer<uint> gGpuMessages;
[[vk::binding(19)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(20)]] StructuredBuffer<float4> gInstancePayload;

#else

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
[[vk::binding(27)]] RWStructuredBuffer<uint> gGpuMessages;
[[vk::binding(28)]] StructuredBuffer<PackedView> gPackedViews;
[[vk::binding(29)]] RWStructuredBuffer<ClusterDagOccludedCluster> gPass1OccludedClusters;
[[vk::binding(30)]] RWStructuredBuffer<uint> gPass1OccludedClusterArgs;
[[vk::binding(31)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(32)]] StructuredBuffer<float4> gInstancePayload;

// Per-group state of one input node's walk (one 64-lane group owns one input node at a time).
groupshared uint sFrontier[2][kDagFrontierCapacity];   // Ping-pong node indices of the current and next level.
groupshared uint sFrontierCount[2];                     // Append cursors; may run past capacity (clamped on read).
groupshared uint sNeedsRootFallback;                    // Set when part of the subtree cannot be traversed.
groupshared uint sQueueWriteTotal;                      // Queue appends attempted by this group (flushed once).
groupshared uint sQueueStored;                          // Queue appends stored by this group (flushed once).

#endif

/// Everything the traversal needs about one queue item (its DAG instance and its view), loaded once per input node.
struct DagWalkContext
{
    uint dagInstanceIndex;   // Index into `gDagInstances`.
    uint instanceIndex;      // GPU Scene slot of section 0; section `s` is slot `+ s`, with its own material (sections
                             // share materials in any order, so `material + s` is not the section's material).
    uint sectionCount;       // At least 1.
    uint rootNodeIndex;      // BVH root, start of the root-group walk.
    PackedTransform3x4 worldFromLocal;
    float maxScale;
    bool hasLocalBounds;            // The instance deforms: its payload local bounds replace every cooked cull sphere.
    float3 localBoundsWorldCenter;  // World sphere around the payload local bounds (valid when `hasLocalBounds`).
    float localBoundsWorldRadius;
    uint viewIndex;          // Index into `gPackedViews`, carried by every queue item and visible cluster.
    CullingViewParams view;  // Matrices, viewport and Hi-Z of the view.
    float projScale;         // LOD projection scale of the view.
    float pixelThreshold;    // LOD pixel error of the view.
    uint cullFlags;          // `kCullFlag*` tests of the view.
    bool canTestHzb;         // The view enables the Hi-Z test and has a Hi-Z.
    bool canRouteSwRaster;   // Small clusters of the view go to the software rasterizer.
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
        gpuMessageSendOncePerFrame(
            gGpuMessages, kGpuMessageClusterDagPageRingOverflow, uint3(counts.ringOverflows, 0u, 0u)
        );
    }
}

float getTransformMaxScale(PackedTransform3x4 worldFromLocal)
{
    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);
    return max(length(col0), max(length(col1), length(col2)));
}

/// Projects a local-space error sphere of the instance to screen pixels of the walk's view.
float evaluateWorldProjectedError(DagWalkContext ctx, float3 localCenter, float localRadius, float localError)
{
    const float3 worldCenter = transformPoint(ctx.worldFromLocal, localCenter);
    const float worldRadius = localRadius * ctx.maxScale;
    const float distToCenter = length(worldCenter - ctx.view.cameraPosition);
    const float distToSurface = max(distToCenter - worldRadius, 0.0f);
    const float worldError = (localError >= 3.4e38f) ? localError : (localError * ctx.maxScale);
    return computeProjectedClusterError(worldError, distToSurface, ctx.projScale);
}

DagWalkContext loadDagWalkContext(ClusterDagQueueItem item)
{
    const ClusterDagInstanceRecord record = gDagInstances[item.dagInstanceIndex];
    const PackedView packedView = gPackedViews[item.viewIndex];
    DagWalkContext ctx;
    ctx.dagInstanceIndex = item.dagInstanceIndex;
    ctx.viewIndex = item.viewIndex;
    ctx.view = makePackedViewCulling(packedView);
    ctx.projScale = packedView.lodParams.x;
    ctx.pixelThreshold = packedView.lodParams.y;
    ctx.cullFlags = packedView.cullFlags;
    ctx.canTestHzb = isDagCullEnabled(kSpecCullHzb, packedView.cullFlags, kCullFlagHZB) && hasPackedViewHzb(packedView);
    ctx.canRouteSwRaster = (packedView.viewFlags & GP_PACKED_VIEW_FLAG_SW_RASTER) != 0u;
    ctx.instanceIndex = record.instanceIndex;
    ctx.sectionCount = max(record.reserved & kInstanceSectionCountMask, 1u);
    ctx.rootNodeIndex = record.rootNodeIndex;
    ctx.worldFromLocal = gWorldFromLocal[record.instanceIndex];
    ctx.maxScale = getTransformMaxScale(ctx.worldFromLocal);

    float3 localCenter = float3(0.0f, 0.0f, 0.0f);
    float3 localExtent = float3(0.0f, 0.0f, 0.0f);
    ctx.hasLocalBounds = loadInstanceLocalBounds(
        gInstancePayload, gInstanceData[record.instanceIndex].payloadHeader, localCenter, localExtent
    );
    ctx.localBoundsWorldCenter = transformPoint(ctx.worldFromLocal, localCenter);
    ctx.localBoundsWorldRadius = length(localExtent) * ctx.maxScale;
    return ctx;
}

/// Returns the sphere the visibility tests use: the cooked node/cluster sphere, or the instance's payload local bounds
/// when it deforms (cooked bounds no longer enclose a skinned or animated surface; the payload bounds do).
void resolveDagCullSphere(DagWalkContext ctx, inout float3 worldCenter, inout float worldRadius)
{
    if (ctx.hasLocalBounds)
    {
        worldCenter = ctx.localBoundsWorldCenter;
        worldRadius = ctx.localBoundsWorldRadius;
    }
}

/// Returns the instance's root group: the cooker packs groups in BVH order and pushes the root group last, so it is
/// the last group of the last leaf reached by always taking the last child.
#if !defined(GP_DAG_ENTRY_RETEST_CLUSTERS)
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

/// Appends `count` consecutive nodes of the walk's instance and view to a bounded queue; returns true when all of
/// them were stored.
bool appendDagNodes(
    RWStructuredBuffer<ClusterDagQueueItem> queue,
    RWStructuredBuffer<uint> queueArgs,
    DagWalkContext ctx,
    uint firstNode,
    uint count
)
{
    uint base = 0u;
    const uint stored = reserveDagQueueSlots(queueArgs, count, uQueueLimits.x, base);
    for (uint k = 0u; k < stored; ++k)
    {
        queue[base + k] = makeDagQueueItem(ctx.dagInstanceIndex, firstNode + k, ctx.viewIndex);
    }

    uint ignored = 0u;
    InterlockedAdd(sQueueWriteTotal, count, ignored);
    InterlockedAdd(sQueueStored, stored, ignored);
    return stored == count;
}

/// Hands nodes to the next dispatch. Nodes nobody will read (last dispatch or full queue) are covered by the root group.
void spillDagNodes(DagWalkContext ctx, uint firstNode, uint count, bool isLastDispatch)
{
    if (isLastDispatch || !appendDagNodes(gOutQueue, gOutQueueArgs, ctx, firstNode, count))
    {
        sNeedsRootFallback = 1u;
    }
}
#endif

void emitVisibleCluster(
    DagWalkContext ctx,
    uint instanceIndex,
    uint clusterIndex,
    uint materialIndex,
    uint meshletFlags,
    uint lodLevel,
    uint triangleCount,
    bool isSwRaster
)
{
    const uint visibleCapacity = uOutputLimits.x;
    const uint drawsPerView = uOutputLimits.y;
    const bool isPass2 = kDagIsPass2;
    const bool splitSwOnly =
        isDagCullEnabled(kSpecCullSplitSwRaster, ctx.cullFlags, kCullFlagSplitSwRaster) && isSwRaster;
    const uint packedFlags = meshletFlags | (isSwRaster ? GP_VISIBLE_CLUSTER_FLAG_SW_RASTER : 0u) |
                             ((lodLevel & GP_VISIBLE_CLUSTER_LOD_MASK) << GP_VISIBLE_CLUSTER_LOD_SHIFT) |
                             ((ctx.viewIndex & GP_VISIBLE_CLUSTER_VIEW_MASK) << GP_VISIBLE_CLUSTER_VIEW_SHIFT);

    uint outSlot = 0u;
    InterlockedAdd(gDagStats[kStatClustersSelected], 1u, outSlot);
    if (outSlot >= visibleCapacity)
    {
        // The shared list holds every view's slice, so it fills no sooner than any one view's HW, SW or disoccluded list.
        uint ignoredDrop = 0u;
        InterlockedAdd(gDagStats[kStatVisibleClustersDropped], 1u, ignoredDrop);
        gpuMessageSendOncePerFrame(gGpuMessages, kGpuMessageClusterDagVisibleClusterOverflow, uint3(visibleCapacity, 0u, 0u));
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
        if (isPass2)
        {
            const uint swSlot = appendSwRasterCluster(gSwIndirectArgs, kSwRasterArgsPass2Offset, drawsPerView);
            if (swSlot < drawsPerView)
            {
                gDisoccludedSwClusterIndices[swSlot] = outSlot;
            }
        }
        else
        {
            const uint swSlot = appendSwRasterCluster(gSwIndirectArgs, 0u, drawsPerView);
            if (swSlot < drawsPerView)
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
        InterlockedAdd(gClusterIndirectCounts[getClusterDagViewCountSlot(ctx.viewIndex)], 1u, hwSlot);
        if (hwSlot < drawsPerView)
        {
            gClusterIndirectArgs[ctx.viewIndex * drawsPerView + hwSlot] = drawArgs;
        }

        // shortcut: one disoccluded list, fed by every view reaching pass 2; only the main view has a Hi-Z today, so
        // only it does. Give it per-view slices when a second view gets one.
        if (isPass2)
        {
            uint disSlot = 0u;
            InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotDisoccluded], 1u, disSlot);
            if (disSlot < drawsPerView)
            {
                gDisoccludedClusterArgs[disSlot] = drawArgs;
            }
        }
    }
}

#if defined(GP_DAG_ENTRY_RETEST_CLUSTERS)

/// Pass-2 indirect re-test of Pass-1 Hi-Z-occluded clusters against this frame's Pass-1 Hi-Z (`HZBPass1`).
/// Frustum, normal-cone, subpixel, LOD cut, and page residency already passed in Pass 1; surviving clusters emit
/// into the Pass-2 disoccluded HW/SW lists.
[numthreads(64, 1, 1)]
void retestOccludedClustersCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint capacity = uOutputLimits.w;
    const uint total = getDagQueueStoredCount(gInOccludedClusterArgs[kDagQueueArgsWriteTotal], capacity);
    const uint stride = kDagMaxDispatchGroupsX * 64u;
    uint ignored = 0u;

    for (uint idx = dispatchThreadId.x; idx < total; idx += stride)
    {
        const ClusterDagOccludedCluster rec = gInOccludedClusters[idx];
        const DagWalkContext ctx = loadDagWalkContext(makeDagQueueItem(rec.dagInstanceIndex, 0u, rec.viewIndex));
        const Meshlet meshlet = gMeshlets[rec.clusterIndex];
        const MeshletBounds mb = gMeshletBounds[rec.clusterIndex];
        const float3 cWorldCenter = transformPoint(ctx.worldFromLocal, mb.center);
        const float cWorldRadius = mb.radius * ctx.maxScale;
        float3 cullCenter = cWorldCenter;
        float cullRadius = cWorldRadius;
        resolveDagCullSphere(ctx, cullCenter, cullRadius);

        if (ctx.canTestHzb && isSphereOccludedByHZB(ctx.view, gHZB, gPointClampSampler, cullCenter, cullRadius))
        {
            InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
            continue;
        }

        const uint lodLevel = rec.packedFlags & GP_VISIBLE_CLUSTER_LOD_MASK;
        const bool isPagedCluster = (rec.packedFlags & kDagOccludedClusterFlagPaged) != 0u;
        const uint meshletFlags = getMeshletFlags(meshlet);
        const uint triCount = getMeshletTriangleCount(meshlet);
        const uint emitFlags = meshletFlags | (isPagedCluster ? GP_VISIBLE_CLUSTER_FLAG_PAGED : 0u);
        const bool isSwRaster = ctx.canRouteSwRaster && isClusterSwRasterCandidate(
            ctx.view.viewProj, ctx.view.viewportSize, cWorldCenter, cWorldRadius, triCount, meshletFlags
        );
        const uint sectionOffset = min(meshlet.materialSlot, ctx.sectionCount - 1u);
        emitVisibleCluster(
            ctx,
            ctx.instanceIndex + sectionOffset,
            rec.clusterIndex,
            gInstanceData[ctx.instanceIndex + sectionOffset].materialIndex,
            emitFlags,
            lodLevel,
            triCount,
            isSwRaster
        );
    }
}

#else

/// Applies the per-cluster frustum, cone, subpixel and Two-Pass Reverse-Z Hi-Z tests to one selected cluster and emits
/// survivors. Pass-1 Hi-Z-occluded clusters are deferred to `gPass1OccludedClusters` for Pass-2 re-testing; if that
/// list is full, the cluster falls through and emits in Pass 1 so no geometry is lost.
void cullAndEmitCluster(DagWalkContext ctx, uint clusterIdx, uint lodLevel)
{
    uint ignored = 0u;

    bool isPagedCluster = false;
    if (isDagCullEnabled(kSpecCullPageStreaming, ctx.cullFlags, kCullFlagPageStreaming))
    {
        // A deforming instance reads its skinned copy of the resident streams: a page holds the bind pose only.
        isPagedCluster =
            !ctx.hasLocalBounds && gClusterPageFixups[clusterIdx].pageIndex != GP_CLUSTER_PAGE_INVALID_INDEX;
    }

    const Meshlet meshlet = gMeshlets[clusterIdx];
    const MeshletBounds mb = gMeshletBounds[clusterIdx];
    const float3 cWorldCenter = transformPoint(ctx.worldFromLocal, mb.center);
    const float cWorldRadius = mb.radius * ctx.maxScale;
    const uint meshletFlags = getMeshletFlags(meshlet);
    float3 cullCenter = cWorldCenter;
    float cullRadius = cWorldRadius;
    resolveDagCullSphere(ctx, cullCenter, cullRadius);

    if (isDagCullEnabled(kSpecCullFrustum, ctx.cullFlags, kCullFlagFrustum) &&
        !isSphereInFrustum(ctx.view, cullCenter, cullRadius))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }
    // A deforming cluster's cooked normal cone is stale: never cone-cull it.
    if (isDagCullEnabled(kSpecCullNormalCone, ctx.cullFlags, kCullFlagNormalCone) && !ctx.hasLocalBounds &&
        (meshletFlags & GP_MESHLET_FLAG_DOUBLE_SIDED) == 0u &&
        isConeBackfacing(ctx.view, ctx.worldFromLocal, cWorldCenter, cWorldRadius, mb.coneAxis, mb.coneCutoff))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }
    if (isDagCullEnabled(kSpecCullSubpixel, ctx.cullFlags, kCullFlagSubpixel) &&
        isSphereSubpixel(ctx.view, cullCenter, cullRadius))
    {
        InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
        return;
    }
    if (ctx.canTestHzb && isSphereOccludedByHZB(ctx.view, gHZB, gPointClampSampler, cullCenter, cullRadius))
    {
        if (kDagIsPass2)
        {
            InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
            return;
        }
        uint occludedSlot = 0u;
        if (reserveDagClusterSlots(gPass1OccludedClusterArgs, 1u, uOutputLimits.w, occludedSlot) != 0u)
        {
            InterlockedAdd(gDagStats[kStatClustersCulled], 1u, ignored);
            ClusterDagOccludedCluster rec;
            rec.dagInstanceIndex = ctx.dagInstanceIndex;
            rec.clusterIndex = clusterIdx;
            rec.viewIndex = ctx.viewIndex;
            rec.packedFlags = (lodLevel & GP_VISIBLE_CLUSTER_LOD_MASK) |
                              (isPagedCluster ? kDagOccludedClusterFlagPaged : 0u);
            gPass1OccludedClusters[occludedSlot] = rec;
            return;
        }
    }

    const uint triCount = getMeshletTriangleCount(meshlet);
    const uint emitFlags = meshletFlags | (isPagedCluster ? GP_VISIBLE_CLUSTER_FLAG_PAGED : 0u);
    const bool isSwRaster = ctx.canRouteSwRaster && isClusterSwRasterCandidate(
        ctx.view.viewProj, ctx.view.viewportSize, cWorldCenter, cWorldRadius, triCount, meshletFlags
    );
    const uint sectionOffset = min(meshlet.materialSlot, ctx.sectionCount - 1u);
    emitVisibleCluster(
        ctx,
        ctx.instanceIndex + sectionOffset,
        clusterIdx,
        gInstanceData[ctx.instanceIndex + sectionOffset].materialIndex,
        emitFlags,
        lodLevel,
        triCount,
        isSwRaster
    );
}

/// Emits the clusters of one leaf-node group that belong to the crack-free LOD cut.
void emitGroupCut(DagWalkContext ctx, uint groupIndex)
{
    const float pixelThreshold = ctx.pixelThreshold;
    const bool pageStreamingEnabled = isDagCullEnabled(kSpecCullPageStreaming, ctx.cullFlags, kCullFlagPageStreaming);
    const ClusterGroup group = gClusterGroups[groupIndex];
    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatGroupsEvaluated], 1u, ignored);

    const float projParentErr =
        evaluateWorldProjectedError(ctx, group.parentBoundsCenter, group.parentBoundsRadius, group.parentError);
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
                ctx, srcGroup.parentBoundsCenter, srcGroup.parentBoundsRadius, srcGroup.parentError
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
uint visitDagNode(DagWalkContext ctx, uint nodeIndex, out uint outFirstChild)
{
    outFirstChild = 0u;
    uint ignored = 0u;
    InterlockedAdd(gDagStats[kStatNodesVisited], 1u, ignored);

    const ClusterHierarchyNode node = gClusterNodes[nodeIndex];
    float3 nodeWorldCenter = transformPoint(ctx.worldFromLocal, node.boundsCenter);
    float nodeWorldRadius = node.boundsRadius * ctx.maxScale;
    resolveDagCullSphere(ctx, nodeWorldCenter, nodeWorldRadius);   // LOD error below keeps the cooked sphere.

    // 1. Conservative LOD pruning: if even `maxParentError` projects <= threshold, a coarser ancestor won.
    const float maxProjParentErr =
        evaluateWorldProjectedError(ctx, node.boundsCenter, node.boundsRadius, node.maxParentError);
    if (maxProjParentErr <= ctx.pixelThreshold)
    {
        InterlockedAdd(gDagStats[kStatNodesPrunedByError], 1u, ignored);
        return 0u;
    }

    // 2. Frustum culling.
    if (isDagCullEnabled(kSpecCullFrustum, ctx.cullFlags, kCullFlagFrustum) &&
        !isSphereInFrustum(ctx.view, nodeWorldCenter, nodeWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatNodesFrustumCulled], 1u, ignored);
        return 0u;
    }

    // 3. Two-Pass Reverse-Z Hi-Z occlusion: pass 1 hands the node to pass 2, which re-tests it against this frame.
    if (ctx.canTestHzb && isSphereOccludedByHZB(ctx.view, gHZB, gPointClampSampler, nodeWorldCenter, nodeWorldRadius))
    {
        InterlockedAdd(gDagStats[kStatNodesHzbCulled], 1u, ignored);
        if (!kDagIsPass2 && !appendDagNodes(gPass1OccludedNodes, gPass1OccludedNodeArgs, ctx, nodeIndex, 1u))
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
    const uint inputCapacity = isInstanceInput ? (uQueueLimits.y * uQueueLimits.w) : uQueueLimits.x;
    const uint inputCount = getDagQueueStoredCount(gInQueueArgs[kDagQueueArgsWriteTotal], inputCapacity);
    // Roots come from the args, not `uQueueLimits.y`: `ClusterDagSeedCull.hlsl` may have compacted the list.
    const uint instanceCount = max(inputCount / max(uQueueLimits.w, 1u), 1u);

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
            // Roots are view-major: inputs `[v * instanceCount, (v + 1) * instanceCount)` are view `v`'s instances.
            const uint dagInstanceIndex = inputIndex % instanceCount;
            item = makeDagQueueItem(
                dagInstanceIndex, gDagInstances[dagInstanceIndex].rootNodeIndex, inputIndex / instanceCount
            );
        }
        else
        {
            item = gInQueue[inputIndex];
        }
        const DagWalkContext ctx = loadDagWalkContext(item);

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
                const uint childCount = visitDagNode(ctx, sFrontier[cur][lane], firstChild);
                if (childCount != 0u && isLastLevel)
                {
                    spillDagNodes(ctx, firstChild, childCount, isLastDispatch);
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
                        spillDagNodes(ctx, firstChild + kept, childCount - kept, isLastDispatch);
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
        if (sQueueStored < sQueueWriteTotal)
        {
            gpuMessageSendOncePerFrame(
                gGpuMessages, kGpuMessageClusterDagNodeQueueOverflow, uint3(sQueueWriteTotal, sQueueStored, 0u)
            );
        }
    }
}

#endif
#endif
