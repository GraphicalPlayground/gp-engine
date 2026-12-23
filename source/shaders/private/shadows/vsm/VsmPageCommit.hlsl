// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map dirty-page commit compute shader (P4.4):
//   Copies a 128x128 rasterized Reverse-Z depth page (`gPageDepth`, `D32_Float`) into its assigned slot and slice
//   (`0` = dynamic, `1` = static) inside `VSM.PhysicalPagePool` (`RWTexture2DArray<uint>`).

#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

uint4 uCommitParams;   // x: physicalPageIndex, y: atlasPagesX, z: sliceIndex, w: first texel in `gPageDepth` (x | y << 16).

[[vk::binding(1)]] Texture2D<float> gPageDepth;
[[vk::binding(2)]] RWTexture2DArray<uint> gPhysicalPagePool;

[numthreads(8, 8, 1)]
void commitPageCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= GP_VSM_PAGE_SIZE || dtid.y >= GP_VSM_PAGE_SIZE)
    {
        return;
    }

    const uint2 firstTexel = uint2(uCommitParams.w & 0xFFFFu, uCommitParams.w >> 16u);
    const float depth = gPageDepth.Load(int3(int2(firstTexel + dtid.xy), 0));
    const uint atlasPagesX = max(uCommitParams.y, 1u);
    const uint3 poolCoord = vsmPhysicalPageTexelCoord(uCommitParams.x, dtid.xy, atlasPagesX, uCommitParams.z);
    gPhysicalPagePool[poolCoord] = asuint(depth);
}
