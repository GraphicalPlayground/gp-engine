// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Single-pass full-chain conservative min-depth Hi-Z pyramid builder (SPD-style, up to 13 mips / 4096x4096 -> 1x1).
// Depth uses Reverse-Z [0, 1] GreaterEqual (1 = near, 0 = far), so min() yields the farthest conservative occluder
// depth in every tile, and 1.0 is the identity element for out-of-bounds lanes.
//
// Phase 1: Every 16x16 workgroup covers a 64x64 mip-0 tile (4x4 per thread), reducing mip 0 -> 1 -> 2 in registers
//          and mip 2 -> 3 -> 4 -> 5 -> 6 via LDS, writing one bridge texel per workgroup into globallycoherent mip 6.
// Phase 2: When mipCount > 7, an atomic workgroup counter elects the single last workgroup to synchronize on mip 6
//          and reduce mip 6 (at most 64x64) -> 7 -> 8 -> 9 -> 10 -> 11 -> 12 down to 1x1, then resets the counter.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uSourceSize;   // xy: SceneDepth dimensions (pixels), zw: HZB mip 0 dimensions (power-of-two texels).
uint4 uSpdParams;     // x: mipCount [1..13], y: totalWorkgroups, z: groupsX, w: groupsY.

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip0;
[[vk::binding(3)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip1;
[[vk::binding(4)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip2;
[[vk::binding(5)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip3;
[[vk::binding(6)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip4;
[[vk::binding(7)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip5;
[[vk::binding(8)]] [[vk::image_format("r32f")]] globallycoherent RWTexture2D<float> gHZBMip6;
[[vk::binding(9)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip7;
[[vk::binding(10)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip8;
[[vk::binding(11)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip9;
[[vk::binding(12)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip10;
[[vk::binding(13)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip11;
[[vk::binding(14)]] [[vk::image_format("r32f")]] RWTexture2D<float> gHZBMip12;
[[vk::binding(15)]] globallycoherent RWStructuredBuffer<uint> gSpdCounter;

groupshared float gs_depth[16][16];
groupshared uint gs_workgroupCounter;

uint2 mipSize(uint2 baseSize, uint mip)
{
    return max(baseSize >> mip, uint2(1u, 1u));
}

float sampleConservativeMip0(uint2 p0, uint2 srcSize, uint2 hzbSize, float2 scale)
{
    if (p0.x >= hzbSize.x || p0.y >= hzbSize.y)
    {
        return 1.0f;
    }

    const uint2 pMin = min(uint2(floor(float2(p0) * scale)), srcSize - 1u);
    const uint2 pMaxRaw = uint2(ceil(float2(p0 + 1u) * scale));
    const uint2 pMax = min(max(pMaxRaw, pMin + 1u) - 1u, srcSize - 1u);

    float minDepth = 1.0f;
    for (uint py = pMin.y; py <= pMax.y; ++py)
    {
        for (uint px = pMin.x; px <= pMax.x; ++px)
        {
            minDepth = min(minDepth, gSceneDepth.Load(int3(px, py, 0)));
        }
    }

    gHZBMip0[p0] = minDepth;
    return minDepth;
}

float loadBridgeMip6(uint2 p, uint2 m6Size)
{
    if (p.x < m6Size.x && p.y < m6Size.y)
    {
        return gHZBMip6[p];
    }
    return 1.0f;
}

[numthreads(16, 16, 1)]
void mainCS(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    const uint2 srcSize = uint2(max(uSourceSize.xy, float2(1.0f, 1.0f)));
    const uint2 hzbSize = uint2(max(uSourceSize.zw, float2(1.0f, 1.0f)));
    const float2 scale = uSourceSize.xy / max(uSourceSize.zw, float2(1.0f, 1.0f));
    const uint mipCount = max(uSpdParams.x, 1u);
    const uint totalWorkgroups = max(uSpdParams.y, 1u);
    const uint lx = gtid.x;
    const uint ly = gtid.y;

    const uint2 m1Size = mipSize(hzbSize, 1u);
    const uint2 m2Size = mipSize(hzbSize, 2u);
    const uint2 m3Size = mipSize(hzbSize, 3u);
    const uint2 m4Size = mipSize(hzbSize, 4u);
    const uint2 m5Size = mipSize(hzbSize, 5u);
    const uint2 m6Size = mipSize(hzbSize, 6u);

    // Phase 1: Reduce 64x64 mip-0 tile -> mips 0..2 in registers, then mips 3..6 in LDS.
    const uint2 tileBase0 = gid.xy * 64u + uint2(lx * 4u, ly * 4u);
    float d1[2][2];
    [unroll]
    for (uint qy = 0u; qy < 2u; ++qy)
    {
        [unroll]
        for (uint qx = 0u; qx < 2u; ++qx)
        {
            const uint2 qBase0 = tileBase0 + uint2(qx * 2u, qy * 2u);
            const float a = sampleConservativeMip0(qBase0 + uint2(0u, 0u), srcSize, hzbSize, scale);
            const float b = sampleConservativeMip0(qBase0 + uint2(1u, 0u), srcSize, hzbSize, scale);
            const float c = sampleConservativeMip0(qBase0 + uint2(0u, 1u), srcSize, hzbSize, scale);
            const float d = sampleConservativeMip0(qBase0 + uint2(1u, 1u), srcSize, hzbSize, scale);
            const float v1 = min(min(a, b), min(c, d));
            d1[qy][qx] = v1;

            const uint2 p1 = gid.xy * 32u + uint2(lx * 2u + qx, ly * 2u + qy);
            if (mipCount > 1u && p1.x < m1Size.x && p1.y < m1Size.y)
            {
                gHZBMip1[p1] = v1;
            }
        }
    }

    const float d2 = min(min(d1[0][0], d1[0][1]), min(d1[1][0], d1[1][1]));
    const uint2 p2 = gid.xy * 16u + uint2(lx, ly);
    if (mipCount > 2u && p2.x < m2Size.x && p2.y < m2Size.y)
    {
        gHZBMip2[p2] = d2;
    }
    gs_depth[ly][lx] = d2;
    GroupMemoryBarrierWithGroupSync();

    if (((lx | ly) & 1u) == 0u)
    {
        const float d3 = min(
            min(gs_depth[ly][lx], gs_depth[ly][lx + 1u]),
            min(gs_depth[ly + 1u][lx], gs_depth[ly + 1u][lx + 1u])
        );
        const uint2 p3 = gid.xy * 8u + uint2(lx >> 1u, ly >> 1u);
        if (mipCount > 3u && p3.x < m3Size.x && p3.y < m3Size.y)
        {
            gHZBMip3[p3] = d3;
        }
        gs_depth[ly][lx] = d3;
    }
    GroupMemoryBarrierWithGroupSync();

    if (((lx | ly) & 3u) == 0u)
    {
        const float d4 = min(
            min(gs_depth[ly][lx], gs_depth[ly][lx + 2u]),
            min(gs_depth[ly + 2u][lx], gs_depth[ly + 2u][lx + 2u])
        );
        const uint2 p4 = gid.xy * 4u + uint2(lx >> 2u, ly >> 2u);
        if (mipCount > 4u && p4.x < m4Size.x && p4.y < m4Size.y)
        {
            gHZBMip4[p4] = d4;
        }
        gs_depth[ly][lx] = d4;
    }
    GroupMemoryBarrierWithGroupSync();

    if (((lx | ly) & 7u) == 0u)
    {
        const float d5 = min(
            min(gs_depth[ly][lx], gs_depth[ly][lx + 4u]),
            min(gs_depth[ly + 4u][lx], gs_depth[ly + 4u][lx + 4u])
        );
        const uint2 p5 = gid.xy * 2u + uint2(lx >> 3u, ly >> 3u);
        if (mipCount > 5u && p5.x < m5Size.x && p5.y < m5Size.y)
        {
            gHZBMip5[p5] = d5;
        }
        gs_depth[ly][lx] = d5;
    }
    GroupMemoryBarrierWithGroupSync();

    if (lx == 0u && ly == 0u)
    {
        const float d6 = min(
            min(gs_depth[0][0], gs_depth[0][8]),
            min(gs_depth[8][0], gs_depth[8][8])
        );
        if (mipCount > 6u && gid.x < m6Size.x && gid.y < m6Size.y)
        {
            gHZBMip6[gid.xy] = d6;
        }
    }

    if (mipCount <= 7u)
    {
        return;
    }

    // Flush mip-6 bridge writes to device memory before incrementing the global completion counter.
    AllMemoryBarrierWithGroupSync();
    if (lx == 0u && ly == 0u)
    {
        InterlockedAdd(gSpdCounter[0u], 1u, gs_workgroupCounter);
    }
    GroupMemoryBarrierWithGroupSync();

    if (gs_workgroupCounter != (totalWorkgroups - 1u))
    {
        return;
    }

    // Acquire all peer workgroups' mip-6 writes and reset the counter for subsequent dispatches.
    AllMemoryBarrierWithGroupSync();
    if (lx == 0u && ly == 0u)
    {
        gSpdCounter[0u] = 0u;
    }

    // Phase 2: The single surviving workgroup reduces mip 6 (at most 64x64) -> mips 7..12 down to 1x1.
    const uint2 m7Size = mipSize(hzbSize, 7u);
    const uint2 m8Size = mipSize(hzbSize, 8u);
    const uint2 m9Size = mipSize(hzbSize, 9u);
    const uint2 m10Size = mipSize(hzbSize, 10u);
    const uint2 m11Size = mipSize(hzbSize, 11u);

    const uint2 base6 = uint2(lx * 4u, ly * 4u);
    float d7[2][2];
    [unroll]
    for (uint qy2 = 0u; qy2 < 2u; ++qy2)
    {
        [unroll]
        for (uint qx2 = 0u; qx2 < 2u; ++qx2)
        {
            const uint2 qBase6 = base6 + uint2(qx2 * 2u, qy2 * 2u);
            const float a = loadBridgeMip6(qBase6 + uint2(0u, 0u), m6Size);
            const float b = loadBridgeMip6(qBase6 + uint2(1u, 0u), m6Size);
            const float c = loadBridgeMip6(qBase6 + uint2(0u, 1u), m6Size);
            const float d = loadBridgeMip6(qBase6 + uint2(1u, 1u), m6Size);
            const float v7 = min(min(a, b), min(c, d));
            d7[qy2][qx2] = v7;

            const uint2 p7 = uint2(lx * 2u + qx2, ly * 2u + qy2);
            if (p7.x < m7Size.x && p7.y < m7Size.y)
            {
                gHZBMip7[p7] = v7;
            }
        }
    }

    const float d8 = min(min(d7[0][0], d7[0][1]), min(d7[1][0], d7[1][1]));
    const uint2 p8 = uint2(lx, ly);
    if (mipCount > 8u && p8.x < m8Size.x && p8.y < m8Size.y)
    {
        gHZBMip8[p8] = d8;
    }
    gs_depth[ly][lx] = d8;
    GroupMemoryBarrierWithGroupSync();

    if (((lx | ly) & 1u) == 0u)
    {
        const float d9 = min(
            min(gs_depth[ly][lx], gs_depth[ly][lx + 1u]),
            min(gs_depth[ly + 1u][lx], gs_depth[ly + 1u][lx + 1u])
        );
        const uint2 p9 = uint2(lx >> 1u, ly >> 1u);
        if (mipCount > 9u && p9.x < m9Size.x && p9.y < m9Size.y)
        {
            gHZBMip9[p9] = d9;
        }
        gs_depth[ly][lx] = d9;
    }
    GroupMemoryBarrierWithGroupSync();

    if (((lx | ly) & 3u) == 0u)
    {
        const float d10 = min(
            min(gs_depth[ly][lx], gs_depth[ly][lx + 2u]),
            min(gs_depth[ly + 2u][lx], gs_depth[ly + 2u][lx + 2u])
        );
        const uint2 p10 = uint2(lx >> 2u, ly >> 2u);
        if (mipCount > 10u && p10.x < m10Size.x && p10.y < m10Size.y)
        {
            gHZBMip10[p10] = d10;
        }
        gs_depth[ly][lx] = d10;
    }
    GroupMemoryBarrierWithGroupSync();

    if (((lx | ly) & 7u) == 0u)
    {
        const float d11 = min(
            min(gs_depth[ly][lx], gs_depth[ly][lx + 4u]),
            min(gs_depth[ly + 4u][lx], gs_depth[ly + 4u][lx + 4u])
        );
        const uint2 p11 = uint2(lx >> 3u, ly >> 3u);
        if (mipCount > 11u && p11.x < m11Size.x && p11.y < m11Size.y)
        {
            gHZBMip11[p11] = d11;
        }
        gs_depth[ly][lx] = d11;
    }
    GroupMemoryBarrierWithGroupSync();

    if (lx == 0u && ly == 0u && mipCount > 12u)
    {
        const float d12 = min(
            min(gs_depth[0][0], gs_depth[0][8]),
            min(gs_depth[8][0], gs_depth[8][8])
        );
        gHZBMip12[uint2(0u, 0u)] = d12;
    }
}
