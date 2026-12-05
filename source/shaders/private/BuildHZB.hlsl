// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Single-pass 5-mip conservative min-depth Hi-Z pyramid builder.
// Depth uses Reverse-Z [0, 1] GreaterEqual (1 = near, 0 = far), so min() yields the farthest conservative occluder
// depth in every tile. Dispatch with (hzbWidth / 16, hzbHeight / 16, 1) where hzbWidth/Height are multiples of 16.

#include "DeferredCommon.hlsli"

float4 uSourceSize;   // xy: SceneDepth dimensions (pixels), zw: HZB mip 0 dimensions (pixels).

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip0;
[[vk::binding(3)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip1;
[[vk::binding(4)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip2;
[[vk::binding(5)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip3;
[[vk::binding(6)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip4;

groupshared float gs_depth[16][16];

[numthreads(16, 16, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID)
{
    const uint2 srcSize = uint2(max(uSourceSize.xy, float2(1.0f, 1.0f)));
    const uint2 hzbSize = uint2(max(uSourceSize.zw, float2(1.0f, 1.0f)));
    const float2 scale = uSourceSize.xy / max(uSourceSize.zw, float2(1.0f, 1.0f));

    float d0 = 0.0f;
    if (dtid.x < hzbSize.x && dtid.y < hzbSize.y)
    {
        const uint2 pMin = min(uint2(floor(float2(dtid.xy) * scale)), srcSize - 1u);
        const uint2 pMaxRaw = uint2(ceil(float2(dtid.xy + 1u) * scale));
        const uint2 pMax = min(max(pMaxRaw, pMin + 1u) - 1u, srcSize - 1u);
        const uint2 pSpan = min(pMax - pMin, uint2(3u, 3u));

        d0 = 1.0f;
        for (uint oy = 0u; oy <= pSpan.y; ++oy)
        {
            for (uint ox = 0u; ox <= pSpan.x; ++ox)
            {
                const float sampleDepth = gSceneDepth.Load(int3(pMin + uint2(ox, oy), 0));
                d0 = min(d0, sampleDepth);
            }
        }
        gHZBMip0[dtid.xy] = d0;
    }

    gs_depth[gtid.y][gtid.x] = d0;
    GroupMemoryBarrierWithGroupSync();

    if (((gtid.x | gtid.y) & 1u) == 0u)
    {
        const float d1 = min(
            min(gs_depth[gtid.y][gtid.x], gs_depth[gtid.y][gtid.x + 1u]),
            min(gs_depth[gtid.y + 1u][gtid.x], gs_depth[gtid.y + 1u][gtid.x + 1u])
        );
        if ((dtid.x >> 1u) < (hzbSize.x >> 1u) && (dtid.y >> 1u) < (hzbSize.y >> 1u))
        {
            gHZBMip1[dtid.xy >> 1u] = d1;
        }
        gs_depth[gtid.y][gtid.x] = d1;
    }
    GroupMemoryBarrierWithGroupSync();

    if (((gtid.x | gtid.y) & 3u) == 0u)
    {
        const float d2 = min(
            min(gs_depth[gtid.y][gtid.x], gs_depth[gtid.y][gtid.x + 2u]),
            min(gs_depth[gtid.y + 2u][gtid.x], gs_depth[gtid.y + 2u][gtid.x + 2u])
        );
        if ((dtid.x >> 2u) < (hzbSize.x >> 2u) && (dtid.y >> 2u) < (hzbSize.y >> 2u))
        {
            gHZBMip2[dtid.xy >> 2u] = d2;
        }
        gs_depth[gtid.y][gtid.x] = d2;
    }
    GroupMemoryBarrierWithGroupSync();

    if (((gtid.x | gtid.y) & 7u) == 0u)
    {
        const float d3 = min(
            min(gs_depth[gtid.y][gtid.x], gs_depth[gtid.y][gtid.x + 4u]),
            min(gs_depth[gtid.y + 4u][gtid.x], gs_depth[gtid.y + 4u][gtid.x + 4u])
        );
        if ((dtid.x >> 3u) < (hzbSize.x >> 3u) && (dtid.y >> 3u) < (hzbSize.y >> 3u))
        {
            gHZBMip3[dtid.xy >> 3u] = d3;
        }
        gs_depth[gtid.y][gtid.x] = d3;
    }
    GroupMemoryBarrierWithGroupSync();

    if (gtid.x == 0u && gtid.y == 0u)
    {
        const float d4 = min(
            min(gs_depth[0][0], gs_depth[0][8]),
            min(gs_depth[8][0], gs_depth[8][8])
        );
        if ((dtid.x >> 4u) < (hzbSize.x >> 4u) && (dtid.y >> 4u) < (hzbSize.y >> 4u))
        {
            gHZBMip4[dtid.xy >> 4u] = d4;
        }
    }
}
