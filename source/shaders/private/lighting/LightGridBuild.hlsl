// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Froxel light grid build: count -> prefix sum -> scatter (layout in `LightGridCommon.hlsli`).
//
//   countCS:     one thread per cell counts the local lights touching it: `cells[cell] = { 0, count }`.
//   prefixSumCS: one 1024-thread group turns counts into offsets; a cell that would overflow the index list keeps
//                only what fits, so `offset + count <= capacity` always holds. Writes the header entry.
//   scatterCS:   one thread per cell re-runs the same test and writes its light indices in light order, so the list
//                is deterministic frame to frame (no atomics, no ordering races).
//
// Each entry point uses a contiguous binding set starting at 1 (count: 1-2, prefix: 1, scatter: 1-3), so stripping
// unused bindings never shifts a slot.
//
// shortcut: each cell thread loops over every local light (O(cells * lights)); upgrade to a groupshared light batch
// or a coarse tile pre-cull once scenes carry thousands of lights at 4K.

#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"

static const uint kLightGridBuildGroupSize = 64u;
static const uint kLightGridScanGroupSize = 1024u;

LightGridParams uLightGrid;
LightGridFrustum uLightGridFrustum;

[[vk::binding(1)]] RWStructuredBuffer<uint2> gLightGridCells;
[[vk::binding(2)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(3)]] RWStructuredBuffer<uint> gLightGridIndices;

groupshared uint gsScan[kLightGridScanGroupSize];
groupshared uint gsCarry;

// Cell coordinates of a flat cell index (inverse of `computeLightGridCellIndex`).
uint3 decodeCell(uint cellIndex)
{
    const uint tilesPerSlice = uLightGrid.gridSize.x * uLightGrid.gridSize.y;
    const uint inSlice = cellIndex % tilesPerSlice;
    return uint3(inSlice % uLightGrid.gridSize.x, inSlice / uLightGrid.gridSize.x, cellIndex / tilesPerSlice);
}

[numthreads(kLightGridBuildGroupSize, 1, 1)]
void countCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint cellIndex = dispatchId.x;
    if (cellIndex >= uLightGrid.lights.w)
    {
        return;
    }

    const LightGridCellBounds bounds = computeLightGridCellBounds(uLightGrid, uLightGridFrustum, decodeCell(cellIndex));
    uint count = 0u;
    for (uint lightIndex = uLightGrid.lights.x; lightIndex < uLightGrid.lights.y; ++lightIndex)
    {
        count += doesLightTouchCellBounds(gLights[lightIndex], bounds) ? 1u : 0u;
    }
    gLightGridCells[cellIndex] = uint2(0u, count);
}

[numthreads(kLightGridScanGroupSize, 1, 1)]
void prefixSumCS(uint threadIndex : SV_GroupIndex)
{
    const uint cellCount = uLightGrid.lights.w;
    const uint capacity = uLightGrid.lights.z;
    if (threadIndex == 0u)
    {
        gsCarry = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    for (uint chunk = 0u; chunk < cellCount; chunk += kLightGridScanGroupSize)
    {
        const uint cellIndex = chunk + threadIndex;
        const uint count = (cellIndex < cellCount) ? gLightGridCells[cellIndex].y : 0u;
        gsScan[threadIndex] = count;
        GroupMemoryBarrierWithGroupSync();

        // Hillis-Steele inclusive scan over the chunk.
        for (uint stride = 1u; stride < kLightGridScanGroupSize; stride <<= 1u)
        {
            const uint addend = (threadIndex >= stride) ? gsScan[threadIndex - stride] : 0u;
            GroupMemoryBarrierWithGroupSync();
            gsScan[threadIndex] += addend;
            GroupMemoryBarrierWithGroupSync();
        }

        const uint inclusive = gsScan[threadIndex];
        if (cellIndex < cellCount)
        {
            const uint offset = gsCarry + inclusive - count;
            const uint stored = (offset < capacity) ? min(count, capacity - offset) : 0u;
            gLightGridCells[cellIndex] = uint2(min(offset, capacity), stored);
        }
        GroupMemoryBarrierWithGroupSync();
        if (threadIndex == kLightGridScanGroupSize - 1u)
        {
            gsCarry += inclusive;
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (threadIndex == 0u)
    {
        gLightGridCells[cellCount] = uint2(gsCarry, min(gsCarry, capacity));
    }
}

[numthreads(kLightGridBuildGroupSize, 1, 1)]
void scatterCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint cellIndex = dispatchId.x;
    if (cellIndex >= uLightGrid.lights.w)
    {
        return;
    }

    const uint2 range = gLightGridCells[cellIndex];
    const LightGridCellBounds bounds = computeLightGridCellBounds(uLightGrid, uLightGridFrustum, decodeCell(cellIndex));
    uint written = 0u;
    for (uint lightIndex = uLightGrid.lights.x; lightIndex < uLightGrid.lights.y && written < range.y; ++lightIndex)
    {
        if (doesLightTouchCellBounds(gLights[lightIndex], bounds))
        {
            gLightGridIndices[range.x + written] = lightIndex;
            ++written;
        }
    }
}
