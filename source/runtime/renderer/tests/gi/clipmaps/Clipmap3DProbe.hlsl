// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/clipmaps/Clipmap3D.hlsli"

Clipmap3DLevelParams gLevel;
uint4 gSlabMin;
uint4 gSlabMax;

[[vk::binding(1, 0)]] RWTexture3D<uint> gClipmapVolume;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> gWriteStats;

uint hashWorldVoxel(int3 worldVoxel)
{
    uint hx = asuint(worldVoxel.x) * 73856093u;
    uint hy = asuint(worldVoxel.y) * 19349663u;
    uint hz = asuint(worldVoxel.z) * 83492791u;
    return (hx ^ hy ^ hz) | 1u;
}

#if defined(GP_CLIPMAP_ENTRY_UPDATE)
[numthreads(4, 4, 4)]
void updateSlabCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint3 logical = gSlabMin.xyz + dispatchThreadId;
    if (any(logical >= gSlabMax.xyz))
    {
        return;
    }

    uint3 phys = clipmapLogicalToPhysical(gLevel, logical);
    float3 worldCenter = clipmapLogicalVoxelToWorldCenter(gLevel, logical);
    int3 worldVoxel = int3(floor(worldCenter * gLevel.voxelSizeAndInvExtent.y));
    gClipmapVolume[phys] = hashWorldVoxel(worldVoxel);
    InterlockedAdd(gWriteStats[0], 1u);
}
#endif

#if defined(GP_CLIPMAP_ENTRY_VERIFY)
[numthreads(4, 4, 4)]
void verifyVolumeCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint res = (uint)gLevel.toroidalOrigin.w;
    if (any(dispatchThreadId >= res.xxx))
    {
        return;
    }

    uint3 logical = dispatchThreadId;
    uint3 phys = clipmapLogicalToPhysical(gLevel, logical);
    float3 worldCenter = clipmapLogicalVoxelToWorldCenter(gLevel, logical);
    int3 worldVoxel = int3(floor(worldCenter * gLevel.voxelSizeAndInvExtent.y));
    uint expected = hashWorldVoxel(worldVoxel);
    uint stored = gClipmapVolume[phys];

    float3 uvw = clipmapWorldToToroidalUvw(gLevel, worldCenter);
    uint3 uvwTexel = uint3(floor(uvw * (float)res)) % res;
    bool uvwMatch = all(uvwTexel == phys);

    int3 roundTripLogical = clipmapWorldToLogicalVoxel(gLevel, worldCenter);
    bool logicalMatch = all(roundTripLogical == int3(logical));

    if (stored == expected && uvwMatch && logicalMatch)
    {
        InterlockedAdd(gWriteStats[1], 1u);
    }
    else
    {
        InterlockedAdd(gWriteStats[2], 1u);
    }
}
#endif
