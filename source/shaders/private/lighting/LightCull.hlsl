// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Tiled light culling (async compute). One thread group per 16x16 screen tile:
//   1. every thread reads its pixel's depth; the group reduces the tile's depth range (sky pixels excluded);
//   2. the tile's depth-bounded frustum slice is enclosed in a world-space AABB (8 reconstructed corners);
//   3. the threads test the scene's point-light spheres against that box in parallel and append the survivors.
// The box is conservative (it encloses the slice), so a light is never wrongly culled, only occasionally kept.
// Output per tile in `gLightGrid`: slot 0 = light count, slots 1.. = light indices.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4x4 uInvViewProj;
uint4 uGrid;   // x: light count, y: tiles along X, z: target width, w: target height.
float4 uLightPosRadius[GP_MAX_SCENE_LIGHTS];

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] RWStructuredBuffer<uint> gLightGrid;

groupshared uint gsMinDepthBits;
groupshared uint gsMaxDepthBits;
groupshared uint gsLightCount;
groupshared float3 gsTileMin;
groupshared float3 gsTileMax;

[numthreads(GP_LIGHT_TILE_SIZE, GP_LIGHT_TILE_SIZE, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 dispatchId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex)
{
    if (groupIndex == 0u)
    {
        gsMinDepthBits = 0x7F7FFFFFu;   // FLT_MAX: positive floats order like their bit patterns.
        gsMaxDepthBits = 0u;
        gsLightCount = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    const float2 targetSize = float2(uGrid.zw);
    if (all(dispatchId.xy < uGrid.zw))
    {
        const float depth = gSceneDepth.Load(int3(dispatchId.xy, 0));
        if (depth > 0.0f)
        {
            InterlockedMin(gsMinDepthBits, asuint(depth));
            InterlockedMax(gsMaxDepthBits, asuint(depth));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    const bool hasGeometry = gsMaxDepthBits != 0u;
    if (groupIndex == 0u && hasGeometry)
    {
        const float minDepth = asfloat(gsMinDepthBits);
        const float maxDepth = asfloat(gsMaxDepthBits);
        const float2 tileMin = float2(groupId.xy * GP_LIGHT_TILE_SIZE);
        const float2 tileMax = min(tileMin + GP_LIGHT_TILE_SIZE, targetSize);

        float3 boxMin = float3(1e30f, 1e30f, 1e30f);
        float3 boxMax = float3(-1e30f, -1e30f, -1e30f);
        for (uint corner = 0u; corner < 8u; ++corner)
        {
            const float2 xy = float2((corner & 1u) ? tileMax.x : tileMin.x, (corner & 2u) ? tileMax.y : tileMin.y);
            const float depth = (corner & 4u) ? maxDepth : minDepth;
            const float3 world = reconstructWorldPositionAt(xy, targetSize, depth, uInvViewProj);
            boxMin = min(boxMin, world);
            boxMax = max(boxMax, world);
        }
        gsTileMin = boxMin;
        gsTileMax = boxMax;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint tileIndex = groupId.y * uGrid.y + groupId.x;
    const uint tileBase = tileIndex * GP_MAX_LIGHTS_PER_TILE;
    if (hasGeometry)
    {
        for (uint lightIndex = groupIndex; lightIndex < uGrid.x; lightIndex += GP_LIGHT_TILE_SIZE * GP_LIGHT_TILE_SIZE)
        {
            const float4 sphere = uLightPosRadius[lightIndex];
            const float3 closest = clamp(sphere.xyz, gsTileMin, gsTileMax);
            const float3 delta = closest - sphere.xyz;
            if (dot(delta, delta) <= sphere.w * sphere.w)
            {
                uint slot = 0u;
                InterlockedAdd(gsLightCount, 1u, slot);
                if (slot < GP_MAX_LIGHTS_PER_TILE - 1u)
                {
                    gLightGrid[tileBase + 1u + slot] = lightIndex;
                }
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (groupIndex == 0u)
    {
        gLightGrid[tileBase] = min(gsLightCount, GP_MAX_LIGHTS_PER_TILE - 1u);
    }
}
