// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Bounded node queues of the cluster DAG traversal (`ClusterDagTraverse.hlsl`).
//
// A queue is a linear array of `ClusterDagQueueItem`s plus one 4-uint indirect-args record:
//   [0] groupCountX   `min(stored, kDagMaxDispatchGroupsX)`: one 64-lane group per node; the consumer grid-strides
//                     past the API limit, so a large queue never needs a wrapped dispatch.
//   [1] groupCountY   1 once anything was stored, else 0 (an empty record is a valid no-op dispatch).
//   [2] groupCountZ   Same as `groupCountY`.
//   [3] writeTotal    Every append attempt, stored or not. `writeTotal - min(writeTotal, capacity)` nodes overflowed,
//                     so overflow is measured instead of silent.
//
// The producing dispatch publishes the record; the next dispatch reads it as its indirect arguments. A queue is never
// read and written by the same dispatch, so there is no ring, no spin loop, and no ready bit to wait on.

#ifndef GP_VIRTUALGEOMETRY_CLUSTER_DAG_QUEUE_HLSLI
#define GP_VIRTUALGEOMETRY_CLUSTER_DAG_QUEUE_HLSLI

#include "/Engine/RenderCore/culling/CullingTypes.hlsli"

static const uint kDagQueueArgsGroupCountX = 0u;
static const uint kDagQueueArgsGroupCountY = 1u;
static const uint kDagQueueArgsGroupCountZ = 2u;
static const uint kDagQueueArgsWriteTotal = 3u;

// Vulkan guarantees `maxComputeWorkGroupCount[0] >= 65535`; larger queues are grid-strided by the consumer.
static const uint kDagMaxDispatchGroupsX = 65535u;

// BVH levels one dispatch walks in groupshared memory (mirrors `kClusterDagLevelsPerDispatch`). With fan-out 4 the
// frontier after 3 levels is 4^3 = 64 nodes, one per lane of the 64-thread group.
static const uint kDagLevelsPerDispatch = 3u;
static const uint kDagFrontierCapacity = 64u;

// `ClusterDagTraverseParams::queueLimits[2]` bits (mirrors `ClusterDagDispatchFlags`).
static const uint kDagDispatchFlagInstanceInput = 1u << 0u;   // Input is `gDagInstances`, not a node queue.
static const uint kDagDispatchFlagLastDispatch = 1u << 1u;    // No dispatch follows: the frontier cannot be stored.

/// Builds a queue item: node `nodeIndex` of instance `dagInstanceIndex`, tested against view `viewIndex`.
ClusterDagQueueItem makeDagQueueItem(uint dagInstanceIndex, uint nodeIndex, uint viewIndex)
{
    ClusterDagQueueItem item;
    item.dagInstanceIndex = dagInstanceIndex;
    item.nodeIndex = nodeIndex;
    item.viewIndex = viewIndex;
    return item;
}

/// Returns how many items a queue holds, given its `writeTotal` and capacity.
uint getDagQueueStoredCount(uint writeTotal, uint capacity)
{
    return min(writeTotal, capacity);
}

/// Writes the args record of a list whose item count is known up front (the instance list).
void writeDagQueueArgs(RWStructuredBuffer<uint> queueArgs, uint itemCount)
{
    const uint hasItems = (itemCount != 0u) ? 1u : 0u;
    queueArgs[kDagQueueArgsGroupCountX] = min(itemCount, kDagMaxDispatchGroupsX);
    queueArgs[kDagQueueArgsGroupCountY] = hasItems;
    queueArgs[kDagQueueArgsGroupCountZ] = hasItems;
    queueArgs[kDagQueueArgsWriteTotal] = itemCount;
}

/// Resets an args record to the empty `{ 0, 0, 0, 0 }` state.
void clearDagQueueArgs(RWStructuredBuffer<uint> queueArgs)
{
    writeDagQueueArgs(queueArgs, 0u);
}

/// Reserves `count` consecutive slots and publishes the consumer's dispatch size (one 64-lane group per node).
/// Returns how many of the `count` items fit; the caller writes exactly that many items starting at `outBase`.
uint reserveDagQueueSlots(RWStructuredBuffer<uint> queueArgs, uint count, uint capacity, out uint outBase)
{
    InterlockedAdd(queueArgs[kDagQueueArgsWriteTotal], count, outBase);
    const uint stored = (outBase < capacity) ? min(count, capacity - outBase) : 0u;
    if (stored != 0u)
    {
        uint ignored = 0u;
        InterlockedMax(queueArgs[kDagQueueArgsGroupCountX], min(outBase + stored, kDagMaxDispatchGroupsX), ignored);
        // Every producer stores the same value, so these plain writes cannot disagree.
        queueArgs[kDagQueueArgsGroupCountY] = 1u;
        queueArgs[kDagQueueArgsGroupCountZ] = 1u;
    }
    return stored;
}

/// Reserves `count` consecutive slots in a 1-thread-per-item list (64 items per workgroup) and publishes the
/// consumer's indirect dispatch size. Returns how many items fit starting at `outBase`.
uint reserveDagClusterSlots(RWStructuredBuffer<uint> clusterArgs, uint count, uint capacity, out uint outBase)
{
    InterlockedAdd(clusterArgs[kDagQueueArgsWriteTotal], count, outBase);
    const uint stored = (outBase < capacity) ? min(count, capacity - outBase) : 0u;
    if (stored != 0u)
    {
        const uint groups = min((outBase + stored + 63u) / 64u, kDagMaxDispatchGroupsX);
        uint ignored = 0u;
        InterlockedMax(clusterArgs[kDagQueueArgsGroupCountX], groups, ignored);
        // Every producer stores the same value, so these plain writes cannot disagree.
        clusterArgs[kDagQueueArgsGroupCountY] = 1u;
        clusterArgs[kDagQueueArgsGroupCountZ] = 1u;
    }
    return stored;
}

#endif   // GP_VIRTUALGEOMETRY_CLUSTER_DAG_QUEUE_HLSLI
