// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map per-page HZB builder (P4.4):
//   One 16x16 compute workgroup downsamples an entire 128x128 physical shadow page from `VSM.PhysicalPagePool`
//   (`Texture2DArray<uint>`, Reverse-Z depth) into a 7-mip conservative Reverse-Z HZB pyramid (`64x64` down to `1x1`)
//   using `min` (farthest depth in Reverse-Z). Zero global atomics.

#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

uint4 uPageHzbParams;   // x: physicalPageIndex, y: atlasPagesX, z: sliceIndex, w: reserved.

[[vk::binding(1)]] Texture2DArray<uint> gPhysicalPagePool;
[[vk::binding(2)]] RWTexture2D<float> gOutHzbMip0;   // 64x64
[[vk::binding(3)]] RWTexture2D<float> gOutHzbMip1;   // 32x32
[[vk::binding(4)]] RWTexture2D<float> gOutHzbMip2;   // 16x16
[[vk::binding(5)]] RWTexture2D<float> gOutHzbMip3;   // 8x8
[[vk::binding(6)]] RWTexture2D<float> gOutHzbMip4;   // 4x4
[[vk::binding(7)]] RWTexture2D<float> gOutHzbMip5;   // 2x2
[[vk::binding(8)]] RWTexture2D<float> gOutHzbMip6;   // 1x1

groupshared float sMip[16][16];

float loadPhysicalDepth(uint2 localPx)
{
    const uint atlasPagesX = max(uPageHzbParams.y, 1u);
    const uint3 coord = vsmPhysicalPageTexelCoord(uPageHzbParams.x, localPx, atlasPagesX, uPageHzbParams.z);
    return asfloat(gPhysicalPagePool.Load(int4(int3(coord), 0)));
}

float min4(float a, float b, float c, float d)
{
    return min(min(a, b), min(c, d));
}

[numthreads(16, 16, 1)]
void mainCS(uint3 gtid : SV_GroupThreadID)
{
    // Each of the 16x16 threads covers an 8x8 block of the 128x128 physical page:
    //   -> 4x4 texels of Mip 0 (64x64)
    //   -> 2x2 texels of Mip 1 (32x32)
    //   -> 1x1 texel  of Mip 2 (16x16)
    float mip1Vals[2][2];

    [unroll]
    for (uint by = 0u; by < 2u; ++by)
    {
        [unroll]
        for (uint bx = 0u; bx < 2u; ++bx)
        {
            float mip0Vals[2][2];
            [unroll]
            for (uint sy = 0u; sy < 2u; ++sy)
            {
                [unroll]
                for (uint sx = 0u; sx < 2u; ++sx)
                {
                    const uint2 mip0Coord = gtid.xy * 4u + uint2(bx * 2u + sx, by * 2u + sy);
                    const uint2 basePx = mip0Coord * 2u;
                    const float d = min4(
                        loadPhysicalDepth(basePx + uint2(0u, 0u)),
                        loadPhysicalDepth(basePx + uint2(1u, 0u)),
                        loadPhysicalDepth(basePx + uint2(0u, 1u)),
                        loadPhysicalDepth(basePx + uint2(1u, 1u))
                    );
                    gOutHzbMip0[mip0Coord] = d;
                    mip0Vals[sy][sx] = d;
                }
            }
            const float d1 = min4(mip0Vals[0][0], mip0Vals[0][1], mip0Vals[1][0], mip0Vals[1][1]);
            gOutHzbMip1[gtid.xy * 2u + uint2(bx, by)] = d1;
            mip1Vals[by][bx] = d1;
        }
    }

    const float d2 = min4(mip1Vals[0][0], mip1Vals[0][1], mip1Vals[1][0], mip1Vals[1][1]);
    gOutHzbMip2[gtid.xy] = d2;
    sMip[gtid.y][gtid.x] = d2;
    GroupMemoryBarrierWithGroupSync();

    // Mip 3 (8x8)
    if (gtid.x < 8u && gtid.y < 8u)
    {
        const uint2 p = gtid.xy * 2u;
        const float d3 = min4(sMip[p.y][p.x], sMip[p.y][p.x + 1u], sMip[p.y + 1u][p.x], sMip[p.y + 1u][p.x + 1u]);
        gOutHzbMip3[gtid.xy] = d3;
        sMip[gtid.y][gtid.x] = d3;
    }
    GroupMemoryBarrierWithGroupSync();

    // Mip 4 (4x4)
    if (gtid.x < 4u && gtid.y < 4u)
    {
        const uint2 p = gtid.xy * 2u;
        const float d4 = min4(sMip[p.y][p.x], sMip[p.y][p.x + 1u], sMip[p.y + 1u][p.x], sMip[p.y + 1u][p.x + 1u]);
        gOutHzbMip4[gtid.xy] = d4;
        sMip[gtid.y][gtid.x] = d4;
    }
    GroupMemoryBarrierWithGroupSync();

    // Mip 5 (2x2)
    if (gtid.x < 2u && gtid.y < 2u)
    {
        const uint2 p = gtid.xy * 2u;
        const float d5 = min4(sMip[p.y][p.x], sMip[p.y][p.x + 1u], sMip[p.y + 1u][p.x], sMip[p.y + 1u][p.x + 1u]);
        gOutHzbMip5[gtid.xy] = d5;
        sMip[gtid.y][gtid.x] = d5;
    }
    GroupMemoryBarrierWithGroupSync();

    // Mip 6 (1x1)
    if (gtid.x == 0u && gtid.y == 0u)
    {
        const float d6 = min4(sMip[0][0], sMip[0][1], sMip[1][0], sMip[1][1]);
        gOutHzbMip6[uint2(0u, 0u)] = d6;
    }
}
