// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU TLSF copy: moves byte ranges inside one buffer for `GpuTlsfAllocator` compaction and similar relocations.
//
// Parallel mode: each workgroup copies one op (at most 64 KiB); the CPU only picks it when no destination overlaps any
// source. Sequential mode: one workgroup replays every op in order. Each step loads up to 1 KiB into registers, syncs,
// then stores, so a left move (`dstOffset < srcOffset`) that overlaps its own source never reads bytes it already wrote:
// step k writes below `src + (k + 1) * 1 KiB`, which is where step k + 1 starts reading.

#include "/Engine/RenderCore/transfer/GpuTlsfCopyLayouts.hlsli"

uint4 uCopyParams;   // x: op count, y: mode (`GP_TLSF_COPY_MODE_*`).

[[vk::binding(1)]] StructuredBuffer<GpuTlsfCopyOp> gCopyOps;
[[vk::binding(2)]] RWStructuredBuffer<uint> gTarget;

[numthreads(GP_TLSF_COPY_GROUP_SIZE, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint lane : SV_GroupIndex)
{
    const bool isSequential = uCopyParams.y == GP_TLSF_COPY_MODE_SEQUENTIAL;
    const uint firstOp = isSequential ? 0u : groupId.x;
    const uint endOp = isSequential ? uCopyParams.x : min(groupId.x + 1u, uCopyParams.x);
    for (uint opIndex = firstOp; opIndex < endOp; ++opIndex)
    {
        const GpuTlsfCopyOp op = gCopyOps[opIndex];
        const uint srcWord = op.srcOffset >> 2u;
        const uint dstWord = op.dstOffset >> 2u;
        const uint wordCount = op.size >> 2u;
        for (uint stepWord = 0u; stepWord < wordCount; stepWord += GP_TLSF_COPY_STEP_BYTES / 4u)
        {
            // Each lane moves 16 bytes; the last lane of the last step moves the 4-byte tail words left over. Counts are
            // compared before adding, so offsets near 4 GiB never wrap.
            const uint laneWord = stepWord + lane * 4u;
            const uint laneCount = (laneWord < wordCount) ? min(4u, wordCount - laneWord) : 0u;
            uint4 words = uint4(0u, 0u, 0u, 0u);
            [unroll]
            for (uint i = 0u; i < 4u; ++i)
            {
                if (i < laneCount)
                {
                    words[i] = gTarget[srcWord + laneWord + i];
                }
            }
            DeviceMemoryBarrierWithGroupSync();
            [unroll]
            for (uint j = 0u; j < 4u; ++j)
            {
                if (j < laneCount)
                {
                    gTarget[dstWord + laneWord + j] = words[j];
                }
            }
            DeviceMemoryBarrierWithGroupSync();
        }
    }
}
