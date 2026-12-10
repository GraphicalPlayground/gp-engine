// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer tile classification pass (RND-903):
//   - `clearCS`: Initializes `gTileIndirectArgs` to `{ 0, 1, 1 }` for each of the `GP_VIS_SHADING_MODEL_COUNT` bins.
//   - `mainCS`:  Classifies each 8x8 screen tile by the set of material shading models present in its pixels and
//                appends the tile coordinate to each active bin's compacted worklist (`gTileWorklists`) while
//                atomically incrementing `gTileIndirectArgs[bin * 3]` for `dispatchIndirectComputeShader`.

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

uint4 uParams;   // x: target width, y: target height, z: maxTilesPerBin, w: unused.

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(3)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(4)]] RWStructuredBuffer<uint> gTileIndirectArgs;
[[vk::binding(5)]] RWStructuredBuffer<uint> gTileWorklists;

[numthreads(GP_VIS_SHADING_MODEL_COUNT, 1, 1)]
void clearCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x < GP_VIS_SHADING_MODEL_COUNT)
    {
        const uint base = dtid.x * 3u;
        gTileIndirectArgs[base + 0u] = 0u;
        gTileIndirectArgs[base + 1u] = 1u;
        gTileIndirectArgs[base + 2u] = 1u;
    }
}

groupshared uint gs_binMask;

[numthreads(GP_VIS_SHADE_TILE_SIZE, GP_VIS_SHADE_TILE_SIZE, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint3 dtid : SV_DispatchThreadID)
{
    if (gtid.x == 0u && gtid.y == 0u)
    {
        gs_binMask = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (dtid.x < uParams.x && dtid.y < uParams.y)
    {
        const uint visId = gVisibilityBuffer.Load(int3(dtid.xy, 0));
        uint bin = GP_VIS_SHADING_MODEL_SKY;
        if (isVisBufferValid(visId))
        {
            const uint clusterSlot = unpackVisBufferClusterSlot(visId);
            const VisibleCluster vc = gVisibleClusters[clusterSlot];
            const GpuMaterial material = gMaterialTable[vc.materialIndex];
            bin = classifyVisMaterialModel(material.textures2AndFlags.y);
        }
        InterlockedOr(gs_binMask, 1u << bin);
    }

    GroupMemoryBarrierWithGroupSync();

    if (gtid.x == 0u && gtid.y == 0u)
    {
        const uint mask = gs_binMask;
        const uint packedTile = packVisTileCoord(groupId.x, groupId.y);
        const uint maxTilesPerBin = uParams.z;
        [unroll]
        for (uint bin = 0u; bin < GP_VIS_SHADING_MODEL_COUNT; ++bin)
        {
            if ((mask & (1u << bin)) != 0u)
            {
                uint outSlot = 0u;
                InterlockedAdd(gTileIndirectArgs[bin * 3u], 1u, outSlot);
                if (outSlot < maxTilesPerBin)
                {
                    gTileWorklists[bin * maxTilesPerBin + outSlot] = packedTile;
                }
            }
        }
    }
}
