// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/lighting/stochastic/StochasticLightingCommon.hlsli"

uint4 gFullAndTileDims;          ///< xy = full-res width/height, zw = 8x8 tile grid width/height.
uint4 gDownsampledDimsAndCount;  ///< xy = half-res width/height, z = total tile count, w = reserved.
float4 gThresholds;              ///< x = reflection roughness threshold, y = sky Reverse-Z epsilon, zw = reserved.

[[vk::binding(1, 0)]] Texture2D<float> gSceneDepth;
[[vk::binding(2, 0)]] Texture2D<float4> gWorldNormal;
[[vk::binding(3, 0)]] RWTexture2D<float> gOutDownsampledDepth;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutDownsampledNormal;
[[vk::binding(5, 0)]] RWStructuredBuffer<uint> gOutTileBitmask;
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> gOutGiTileList;
[[vk::binding(7, 0)]] RWStructuredBuffer<uint> gOutReflectionTileList;
[[vk::binding(8, 0)]] RWStructuredBuffer<uint> gOutManyLightsTileList;
[[vk::binding(9, 0)]] RWStructuredBuffer<uint> gOutTileCounters;
[[vk::binding(10, 0)]] Texture2D<float4> gMetallicRoughness;   // `GBufferC`: y = roughness.

groupshared uint gs_tileFlags;
groupshared float gs_depth[8][8];
groupshared float4 gs_normalRoughness[8][8];

[numthreads(8, 8, 1)]
void classifyAndDownsampleCS(
    uint3 groupId : SV_GroupID,
    uint3 groupThreadId : SV_GroupThreadID,
    uint3 dispatchThreadId : SV_DispatchThreadID
)
{
    if (groupThreadId.x == 0u && groupThreadId.y == 0u)
    {
        gs_tileFlags = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    uint2 pixel = dispatchThreadId.xy;
    bool inBounds = (pixel.x < gFullAndTileDims.x) && (pixel.y < gFullAndTileDims.y);

    float depth = 0.0f;
    float4 normRough = float4(0.0f, 1.0f, 0.0f, 1.0f);
    uint localFlags = 0u;

    if (inBounds)
    {
        depth = gSceneDepth.Load(int3(pixel, 0));
        normRough = float4(gWorldNormal.Load(int3(pixel, 0)).xyz, gMetallicRoughness.Load(int3(pixel, 0)).y);

        if (depth > gThresholds.y)
        {
            localFlags |= GP_STOCHASTIC_TILE_HAS_GEOMETRY |
                          GP_STOCHASTIC_TILE_NEEDS_GI |
                          GP_STOCHASTIC_TILE_NEEDS_MANY_LIGHTS;
            if (normRough.w <= gThresholds.x)
            {
                localFlags |= GP_STOCHASTIC_TILE_NEEDS_REFLECTIONS;
            }
        }
    }

    gs_depth[groupThreadId.y][groupThreadId.x] = depth;
    gs_normalRoughness[groupThreadId.y][groupThreadId.x] = normRough;
    if (localFlags != 0u)
    {
        InterlockedOr(gs_tileFlags, localFlags);
    }

    GroupMemoryBarrierWithGroupSync();

    // 1. Half-resolution depth & normal/roughness downsampling (one 2x2 quad per even lane, picking closest Reverse-Z
    //    sample so thin foreground geometry is preserved).
    if ((groupThreadId.x & 1u) == 0u && (groupThreadId.y & 1u) == 0u)
    {
        uint2 halfCoord = pixel >> 1u;
        if (halfCoord.x < gDownsampledDimsAndCount.x && halfCoord.y < gDownsampledDimsAndCount.y)
        {
            uint lx = groupThreadId.x;
            uint ly = groupThreadId.y;
            float bestDepth = gs_depth[ly][lx];
            float4 bestNorm = gs_normalRoughness[ly][lx];

            float d10 = gs_depth[ly][lx + 1u];
            if (d10 > bestDepth)
            {
                bestDepth = d10;
                bestNorm = gs_normalRoughness[ly][lx + 1u];
            }
            float d01 = gs_depth[ly + 1u][lx];
            if (d01 > bestDepth)
            {
                bestDepth = d01;
                bestNorm = gs_normalRoughness[ly + 1u][lx];
            }
            float d11 = gs_depth[ly + 1u][lx + 1u];
            if (d11 > bestDepth)
            {
                bestDepth = d11;
                bestNorm = gs_normalRoughness[ly + 1u][lx + 1u];
            }

            gOutDownsampledDepth[halfCoord] = bestDepth;
            gOutDownsampledNormal[halfCoord] = bestNorm;
        }
    }

    // 2. Single-thread per 8x8 tile writes shared bitmask and appends to compacted consumer tile lists.
    if (groupThreadId.x == 0u && groupThreadId.y == 0u)
    {
        uint2 tileCoord = groupId.xy;
        if (tileCoord.x < gFullAndTileDims.z && tileCoord.y < gFullAndTileDims.w)
        {
            uint tileIdx = tileCoord.y * gFullAndTileDims.z + tileCoord.x;
            uint flags = gs_tileFlags;
            gOutTileBitmask[tileIdx] = flags;

            uint packedCoord = packStochasticTileCoord(tileCoord);
            if ((flags & GP_STOCHASTIC_TILE_HAS_GEOMETRY) != 0u)
            {
                uint dummySlot = 0u;
                InterlockedAdd(gOutTileCounters[GP_STOCHASTIC_COUNTER_GEOMETRY], 1u, dummySlot);
            }
            if ((flags & GP_STOCHASTIC_TILE_NEEDS_GI) != 0u)
            {
                uint slot = 0u;
                InterlockedAdd(gOutTileCounters[GP_STOCHASTIC_COUNTER_GI], 1u, slot);
                if (slot < gDownsampledDimsAndCount.z)
                {
                    gOutGiTileList[slot] = packedCoord;
                }
            }
            if ((flags & GP_STOCHASTIC_TILE_NEEDS_REFLECTIONS) != 0u)
            {
                uint slot = 0u;
                InterlockedAdd(gOutTileCounters[GP_STOCHASTIC_COUNTER_REFLECTIONS], 1u, slot);
                if (slot < gDownsampledDimsAndCount.z)
                {
                    gOutReflectionTileList[slot] = packedCoord;
                }
            }
            if ((flags & GP_STOCHASTIC_TILE_NEEDS_MANY_LIGHTS) != 0u)
            {
                uint slot = 0u;
                InterlockedAdd(gOutTileCounters[GP_STOCHASTIC_COUNTER_MANY_LIGHTS], 1u, slot);
                if (slot < gDownsampledDimsAndCount.z)
                {
                    gOutManyLightsTileList[slot] = packedCoord;
                }
            }
        }
    }
}
