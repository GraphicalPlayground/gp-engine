// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Indirect dispatch args of the software cluster rasterizer (`MicropolyRaster.hlsl:mainCS`, one group per cluster).
//
// The SW args buffer holds one 4-uint record per raster pass (`SwRasterArgs.hpp` mirrors this layout):
//   [0] groupCountX    `min(count, kSwRasterMaxGroupsX)`.
//   [1] groupCountY    `ceil(count / kSwRasterMaxGroupsX)`, at least 1.
//   [2] groupCountZ    Always 1.
//   [3] clusterCount   Clusters appended to the pass's SW index list.
// Vulkan only guarantees 65,535 groups per dimension, so a count past it wraps into Y; the rasterizer linearizes the
// group id back into a list slot and skips the `X * Y - count` padding groups of the last row.
// Pass 1 uses the record at uint 0, pass 2 (disoccluded clusters) the record at uint 4.

#pragma once

static const uint kSwRasterArgsGroupsX = 0u;
static const uint kSwRasterArgsGroupsY = 1u;
static const uint kSwRasterArgsGroupsZ = 2u;
static const uint kSwRasterArgsClusterCount = 3u;
static const uint kSwRasterArgsUintsPerPass = 4u;
static const uint kSwRasterArgsPass2Offset = kSwRasterArgsUintsPerPass;
static const uint kSwRasterMaxGroupsX = 65535u;

/// Writes the empty record `{ 0, 1, 1, 0 }` of the pass at `passOffset`.
void resetSwRasterArgs(RWStructuredBuffer<uint> args, uint passOffset)
{
    args[passOffset + kSwRasterArgsGroupsX] = 0u;
    args[passOffset + kSwRasterArgsGroupsY] = 1u;
    args[passOffset + kSwRasterArgsGroupsZ] = 1u;
    args[passOffset + kSwRasterArgsClusterCount] = 0u;
}

/// Reserves one SW list slot and grows the wrapped group count to cover it. The caller writes the slot only when it is
/// below the list capacity; a slot past it does not grow the dispatch.
uint appendSwRasterCluster(RWStructuredBuffer<uint> args, uint passOffset, uint capacity)
{
    uint slot = 0u;
    InterlockedAdd(args[passOffset + kSwRasterArgsClusterCount], 1u, slot);
    if (slot < capacity)
    {
        // Slots are contiguous, so the maxima over all appends give `min(n, max)` and `ceil(n / max)`.
        InterlockedMax(args[passOffset + kSwRasterArgsGroupsX], min(slot + 1u, kSwRasterMaxGroupsX));
        InterlockedMax(args[passOffset + kSwRasterArgsGroupsY], slot / kSwRasterMaxGroupsX + 1u);
    }
    return slot;
}

/// Linear SW list slot of a wrapped dispatch group: any row past the first exists only once row 0 is full.
uint getSwRasterClusterSlot(uint3 groupId)
{
    return groupId.y * kSwRasterMaxGroupsX + groupId.x;
}
