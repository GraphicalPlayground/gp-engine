// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Per-material Visibility Buffer shading-bin builder (P3.6):
//   - `countCS`   : Counts screen pixels per shading bin (bin 0 = sky, bin `1 + materialIndex` = material).
//   - `reserveCS` : Single-workgroup exclusive prefix sum over `binCount <= 1024` bins, writing `ShadingBinMeta`
//                   (`{ pixelOffset, pixelCount }`), resetting scatter write cursors, and building wrapped
//                   `DispatchIndirectParameters` (`{ groupsX, groupsY, 1 }`, or `{ 0, 1, 1 }` for empty bins).
//   - `scatterCS` : Appends every screen pixel `(x, y)` into its bin's compacted slice in `gShadingBinPixels`,
//                   guaranteeing exact 1:1 full-screen coverage with zero duplicates and zero misses.

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"
#include "/Engine/Shaders/private/visbuffer/shading/ShadingBinCommon.hlsli"

uint4 uParams;   // x: target width, y: target height, z: binCount (<= kMaxShadingBins), w: unused.

#if defined(GP_SHADING_BIN_ENTRY_RESERVE)

[[vk::binding(1)]] StructuredBuffer<uint> gShadingBinCounts;
[[vk::binding(2)]] RWStructuredBuffer<ShadingBinMeta> gShadingBinMeta;
[[vk::binding(3)]] RWStructuredBuffer<uint> gShadingBinWriteCursors;
[[vk::binding(4)]] RWStructuredBuffer<uint> gShadingBinIndirectArgs;

groupshared uint gs_scan[kMaxShadingBins];

[numthreads(kMaxShadingBins, 1, 1)]
void reserveCS(uint3 gtid : SV_GroupThreadID)
{
    const uint bin = gtid.x;
    const uint binCount = min(uParams.z, kMaxShadingBins);
    const uint count = (bin < binCount) ? gShadingBinCounts[bin] : 0u;
    gs_scan[bin] = count;
    GroupMemoryBarrierWithGroupSync();

    // Hillis-Steele inclusive scan over 1024 bins, then convert to exclusive offset (`inclusive - count`).
    [unroll]
    for (uint offset = 1u; offset < kMaxShadingBins; offset <<= 1u)
    {
        uint val = gs_scan[bin];
        if (bin >= offset)
        {
            val += gs_scan[bin - offset];
        }
        GroupMemoryBarrierWithGroupSync();
        gs_scan[bin] = val;
        GroupMemoryBarrierWithGroupSync();
    }

    if (bin < binCount)
    {
        ShadingBinMeta meta;
        meta.pixelOffset = gs_scan[bin] - count;
        meta.pixelCount = count;
        gShadingBinMeta[bin] = meta;
        gShadingBinWriteCursors[bin] = 0u;

        uint groupsX = 0u;
        uint groupsY = 1u;
        if (count > 0u)
        {
            const uint totalGroups = (count + kShadingBinShadeGroupSize - 1u) / kShadingBinShadeGroupSize;
            groupsX = min(totalGroups, kShadingBinMaxDispatchGroupsX);
            groupsY = (totalGroups + kShadingBinMaxDispatchGroupsX - 1u) / kShadingBinMaxDispatchGroupsX;
        }
        const uint argsBase = bin * 3u;
        gShadingBinIndirectArgs[argsBase + 0u] = groupsX;
        gShadingBinIndirectArgs[argsBase + 1u] = groupsY;
        gShadingBinIndirectArgs[argsBase + 2u] = 1u;
    }
}

#else

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;

uint resolvePixelShadingBin(uint2 pixel, uint binCount)
{
    const uint visId = gVisibilityBuffer.Load(int3(pixel, 0));
    if (!isVisBufferValid(visId) || binCount <= 1u)
    {
        return kShadingBinSky;
    }
    const uint clusterSlot = unpackVisBufferClusterSlot(visId);
    const VisibleCluster vc = gVisibleClusters[clusterSlot];
    return min(1u + vc.materialIndex, binCount - 1u);
}

#if defined(GP_SHADING_BIN_ENTRY_SCATTER)

[[vk::binding(3)]] StructuredBuffer<ShadingBinMeta> gShadingBinMeta;
[[vk::binding(4)]] RWStructuredBuffer<uint> gShadingBinWriteCursors;
[[vk::binding(5)]] RWStructuredBuffer<uint> gShadingBinPixels;

[numthreads(kShadingBinBuildTileSize, kShadingBinBuildTileSize, 1)]
void scatterCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uParams.x || dtid.y >= uParams.y)
    {
        return;
    }
    const uint binCount = min(uParams.z, kMaxShadingBins);
    const uint bin = resolvePixelShadingBin(dtid.xy, binCount);

    uint localSlot = 0u;
    if (WaveActiveAllEqual(bin))
    {
        const uint waveCount = WaveActiveCountBits(true);
        const uint laneOffset = WavePrefixCountBits(true);
        uint waveBase = 0u;
        if (WaveIsFirstLane())
        {
            InterlockedAdd(gShadingBinWriteCursors[bin], waveCount, waveBase);
        }
        localSlot = WaveReadLaneFirst(waveBase) + laneOffset;
    }
    else
    {
        InterlockedAdd(gShadingBinWriteCursors[bin], 1u, localSlot);
    }

    const ShadingBinMeta meta = gShadingBinMeta[bin];
    if (localSlot < meta.pixelCount)
    {
        gShadingBinPixels[meta.pixelOffset + localSlot] = packShadingBinPixel(dtid.xy);
    }
}

#else

[[vk::binding(3)]] RWStructuredBuffer<uint> gShadingBinCounts;

[numthreads(kShadingBinBuildTileSize, kShadingBinBuildTileSize, 1)]
void countCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uParams.x || dtid.y >= uParams.y)
    {
        return;
    }
    const uint binCount = min(uParams.z, kMaxShadingBins);
    const uint bin = resolvePixelShadingBin(dtid.xy, binCount);

    uint ignored = 0u;
    if (WaveActiveAllEqual(bin))
    {
        const uint waveCount = WaveActiveCountBits(true);
        if (WaveIsFirstLane())
        {
            InterlockedAdd(gShadingBinCounts[bin], waveCount, ignored);
        }
    }
    else
    {
        InterlockedAdd(gShadingBinCounts[bin], 1u, ignored);
    }
}

#endif
#endif
