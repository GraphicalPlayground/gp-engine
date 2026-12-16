// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Cluster DAG seed culling: compacts the DAG instance list down to the instances the spatial hash kept.
// One thread per `ClusterDagInstanceRecord`: an instance survives when any of its section draw slots is set in the
// `SpatialHashCull.hlsl` candidate mask. Survivors are appended to `gOutDagInstances` and reserve their
// `(instance, view)` roots in `gDagInstanceArgs`, which `seedCS` left at zero. `traverseNodeCS` derives the instance
// count from the args write total, so it walks only the compacted list.

#include "/Engine/Shaders/private/virtualgeometry/ClusterDagQueue.hlsli"

uint4 uSeedParams;   // x: dagInstanceCount, y: viewCount, z: candidate mask word count.

[[vk::binding(1)]] StructuredBuffer<ClusterDagInstanceRecord> gDagInstances;
[[vk::binding(2)]] StructuredBuffer<uint> gCandidateMask;
[[vk::binding(3)]] RWStructuredBuffer<ClusterDagInstanceRecord> gOutDagInstances;
[[vk::binding(4)]] RWStructuredBuffer<uint> gDagInstanceArgs;

/// Returns true when any draw slot in `[firstSlot, firstSlot + slotCount)` survived the spatial hash.
bool isAnySlotVisible(uint firstSlot, uint slotCount)
{
    const uint maskWords = uSeedParams.z;
    for (uint s = 0u; s < slotCount; ++s)
    {
        const uint slot = firstSlot + s;
        const uint word = slot >> 5u;
        if (word < maskWords && (gCandidateMask[word] & (1u << (slot & 31u))) != 0u)
        {
            return true;
        }
    }
    return false;
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint dagInstanceIndex = dtid.x;
    if (dagInstanceIndex >= uSeedParams.x)
    {
        return;
    }

    const ClusterDagInstanceRecord record = gDagInstances[dagInstanceIndex];
    if (!isAnySlotVisible(record.instanceIndex, max(record.reserved & 0xFFFFu, 1u)))
    {
        return;
    }

    // One reservation per survivor keeps its views contiguous, so `base / viewCount` is its compacted index.
    const uint viewCount = uSeedParams.y;
    uint base = 0u;
    const uint stored = reserveDagQueueSlots(gDagInstanceArgs, viewCount, uSeedParams.x * viewCount, base);
    if (stored == viewCount)
    {
        gOutDagInstances[base / viewCount] = record;
    }
}
