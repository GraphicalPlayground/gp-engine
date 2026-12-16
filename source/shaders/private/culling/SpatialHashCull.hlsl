// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU hierarchical spatial-hash block/cell culling compute shader.
// Each thread tests one active 8^3 `SpatialHashCellBlock` against the active `SpatialHashCullingVolume` set (batched
// across view groups), skips empty 2x2x2 sub-blocks using the 64-bit `coarseCellMask`, and compacts surviving draw
// slots from static and dynamic 64-instance chunks into `gOutCandidateInstances`. Trailing threads append all
// unhashed fallback instances so huge or non-cullable objects are never dropped. Every survivor also sets its bit in
// `gOutCandidateMask`, which the cluster DAG seed compaction reads per instance.

#include "/Engine/RenderCore/culling/SpatialHashLayouts.hlsli"

uint4 uSpatialHashParams;   // x: blockCount, y: volumeCount, z: unhashedCount, w: maxCandidateCount.

[[vk::binding(1)]] StructuredBuffer<SpatialHashCullingVolume> gCullingVolumes;
[[vk::binding(2)]] StructuredBuffer<SpatialHashCellBlock> gCellBlocks;
[[vk::binding(3)]] StructuredBuffer<SpatialHashCellHeader> gCellHeaders;
[[vk::binding(4)]] StructuredBuffer<SpatialHashItemChunk> gCellItemChunks;
[[vk::binding(5)]] StructuredBuffer<uint> gInstanceIdList;
[[vk::binding(6)]] StructuredBuffer<uint> gUnhashedInstances;
[[vk::binding(7)]] RWStructuredBuffer<uint> gOutCandidateInstances;
[[vk::binding(8)]] RWStructuredBuffer<uint> gOutCandidateCount;
[[vk::binding(9)]] RWStructuredBuffer<uint> gOutCandidateMask;   // Bit `slot` set per surviving draw slot.

/// Marks draw slot `slot` as surviving in `gOutCandidateMask`.
void markCandidate(uint slot)
{
    InterlockedOr(gOutCandidateMask[slot >> 5u], 1u << (slot & 31u));
}

/// Emits all draw slots from one `SpatialHashCellHeader` into the compacted candidate list.
void emitCellChunks(SpatialHashCellHeader header, uint maxCandidates)
{
    const uint totalChunks = header.staticChunkCount + header.dynamicChunkCount;
    for (uint c = 0u; c < totalChunks; ++c)
    {
        const SpatialHashItemChunk chunk = gCellItemChunks[header.firstChunkIndex + c];
        if (chunk.instanceCount == 0u)
        {
            continue;
        }
        uint outBase = 0u;
        InterlockedAdd(gOutCandidateCount[0u], chunk.instanceCount, outBase);
        for (uint i = 0u; i < chunk.instanceCount; ++i)
        {
            const uint dst = outBase + i;
            const uint slot = gInstanceIdList[chunk.instanceOffset + i];
            markCandidate(slot);
            if (dst < maxCandidates)
            {
                gOutCandidateInstances[dst] = slot;
            }
        }
    }
}

/// Tests one 32-bit half of the 64-bit `coarseCellMask` (`bitOffset` = 0 or 32) and emits intersecting cells.
void processCoarseMaskHalf(
    SpatialHashCellBlock block, uint maskHalf, uint bitOffset, uint volumeCount, uint maxCandidates
)
{
    while (maskHalf != 0u)
    {
        const uint lowBit = firstbitlow(maskHalf);
        maskHalf &= (maskHalf - 1u);

        const uint coarseBit = bitOffset + lowBit;
        const uint firstMorton = coarseBit << 3u;
        const uint3 baseLocal = spatialHashDecodeLocalCellMorton(firstMorton);

        // Coarse 2x2x2 sub-block loose bounds test against the volume set.
        const float cellSize = spatialHashGetCellSize(block.level);
        const float halfCell = cellSize * 0.5f;
        const float subBlockSpan = cellSize * 2.0f;
        const int3 baseCell = block.blockCoord * int(GP_SPATIAL_HASH_CELL_BLOCK_DIM) + int3(baseLocal);
        const float3 subOrigin = float3(baseCell) * cellSize;
        const float3 subMin = subOrigin - float3(halfCell, halfCell, halfCell);
        const float3 subMax = subOrigin + float3(subBlockSpan + halfCell, subBlockSpan + halfCell, subBlockSpan + halfCell);

        bool subVisible = (volumeCount == 0u);
        for (uint v = 0u; v < volumeCount; ++v)
        {
            if (spatialHashIntersectAabbVolume(subMin, subMax, gCullingVolumes[v]))
            {
                subVisible = true;
                break;
            }
        }
        if (!subVisible)
        {
            continue;
        }

        for (uint localOffset = 0u; localOffset < 8u; ++localOffset)
        {
            const SpatialHashCellHeader header = gCellHeaders[block.firstCellOffset + firstMorton + localOffset];
            if (header.totalItemCount > 0u)
            {
                emitCellChunks(header, maxCandidates);
            }
        }
    }
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint blockCount = uSpatialHashParams.x;
    const uint volumeCount = uSpatialHashParams.y;
    const uint unhashedCount = uSpatialHashParams.z;
    const uint maxCandidates = uSpatialHashParams.w;
    const uint idx = dtid.x;

    if (idx < blockCount)
    {
        const SpatialHashCellBlock block = gCellBlocks[idx];
        if ((block.coarseCellMaskLow | block.coarseCellMaskHigh) == 0u || block.chunkCount == 0u)
        {
            return;
        }

        float3 blockMin;
        float3 blockMax;
        spatialHashCalcBlockBounds(block.blockCoord, block.level, blockMin, blockMax);

        bool blockVisible = (volumeCount == 0u);
        for (uint v = 0u; v < volumeCount; ++v)
        {
            if (spatialHashIntersectAabbVolume(blockMin, blockMax, gCullingVolumes[v]))
            {
                blockVisible = true;
                break;
            }
        }
        if (!blockVisible)
        {
            return;
        }

        processCoarseMaskHalf(block, block.coarseCellMaskLow, 0u, volumeCount, maxCandidates);
        processCoarseMaskHalf(block, block.coarseCellMaskHigh, 32u, volumeCount, maxCandidates);
        return;
    }

    const uint unhashedIdx = idx - blockCount;
    if (unhashedIdx < unhashedCount)
    {
        const uint slot = gUnhashedInstances[unhashedIdx];
        markCandidate(slot);
        uint outSlot = 0u;
        InterlockedAdd(gOutCandidateCount[0u], 1u, outSlot);
        if (outSlot < maxCandidates)
        {
            gOutCandidateInstances[outSlot] = slot;
        }
    }
}
