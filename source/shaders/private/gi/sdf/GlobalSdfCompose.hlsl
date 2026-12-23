// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"

Clipmap3DLevelParams gLevel;
uint4 gSlabMin;        ///< xyz = slab logical min, w = levelIndex.
uint4 gSlabMax;        ///< xyz = slab logical max, w = instanceCount.
uint4 gAtlasParams;    ///< x = atlasEdgeBricks, y = unused, z = unused, w = unused.

[[vk::binding(1, 0)]] StructuredBuffer<GlobalSdfInstanceGpu> gInstances;
[[vk::binding(2, 0)]] StructuredBuffer<MeshSdfGpuHeader> gMeshHeaders;
[[vk::binding(3, 0)]] StructuredBuffer<uint> gIndirectionTable;
[[vk::binding(4, 0)]] Texture3D<float> gBrickAtlas;
[[vk::binding(5, 0)]] SamplerState gLinearClampSampler;
[[vk::binding(6, 0)]] [[vk::image_format("r16f")]] RWTexture3D<float> gGlobalSdfVolume;

[numthreads(4, 4, 4)]
void composeSlabCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint3 logical = gSlabMin.xyz + dispatchThreadId;
    if (any(logical >= gSlabMax.xyz))
    {
        return;
    }

    uint levelIndex = gSlabMin.w;
    uint instanceCount = gSlabMax.w;
    uint atlasEdgeBricks = gAtlasParams.x;
    uint res = (uint)gLevel.toroidalOrigin.w;

    float3 worldPos = clipmapLogicalVoxelToWorldCenter(gLevel, logical);
    float bestDist = gLevel.centerAndHalfExtent.w;

    for (uint i = 0u; i < instanceCount; ++i)
    {
        GlobalSdfInstanceGpu inst = gInstances[i];
        float aabbDist = distanceToAabb(worldPos, inst.worldBoundsMin, inst.worldBoundsMax);
        if (aabbDist >= bestDist)
        {
            continue;
        }

        float3 localPos = transformWorldToInstanceLocal(inst, worldPos);
        MeshSdfGpuHeader header = gMeshHeaders[inst.meshSdfIndex];
        float localDist = sampleMeshSdfBrickAtlas(
            header, localPos, gIndirectionTable, gBrickAtlas, gLinearClampSampler, atlasEdgeBricks
        );
        float worldDist = localDist * inst.localToWorldScale;
        bestDist = min(bestDist, worldDist);
    }

    uint3 phys = clipmapLogicalToPhysical(gLevel, logical);
    uint3 stackedCoord = uint3(phys.x, phys.y, levelIndex * res + phys.z);
    gGlobalSdfVolume[stackedCoord] = bestDist;
}
