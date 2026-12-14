// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map screen-space page marking pass (RND-1204):
//   Reconstructs world position from Reverse-Z Visibility Buffer depth (`gSceneDepth`), selects the matching
//   directional clipmap level + any active spot/point VSMs, and atomically marks the projected `(pageX, pageY)`
//   entry in `gVsmPageTable` with `GP_VSM_PAGE_FLAG_REQUESTED`.

#include "/Engine/Shaders/private/shadows/VirtualShadowMaps.hlsli"

float4x4 uInvViewProj;
float4 uCameraPos;    // xyz: camera world pos, w: base clipmap half-extent.
uint4 uMarkParams;    // x: depth width, y: depth height, z: clipmap count, w: total VSM count.

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] StructuredBuffer<VsmProjectionData> gVsmProjections;
[[vk::binding(3)]] RWStructuredBuffer<uint> gVsmPageTable;

[numthreads(8, 8, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uMarkParams.x || dtid.y >= uMarkParams.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(dtid.xy, 0));
    if (depth <= 0.0f)
    {
        return;
    }

    const float2 uv = (float2(dtid.xy) + 0.5f) / float2(float(uMarkParams.x), float(uMarkParams.y));
    const float4 clipPos = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f);
    const float4 worldH = mul(uInvViewProj, clipPos);
    const float3 worldPos = worldH.xyz / max(abs(worldH.w), 1.0e-6f);

    // 1. Directional sun clipmap selection by distance from camera.
    const uint clipmapCount = uMarkParams.z;
    if (clipmapCount > 0u)
    {
        const float dist = length(worldPos - uCameraPos.xyz);
        const float baseExtent = max(uCameraPos.w, 0.5f);
        uint level = 0u;
        [unroll]
        for (uint l = 0u; l < 8u; ++l)
        {
            if (l < clipmapCount && dist > baseExtent * float(1u << l))
            {
                level = min(l + 1u, clipmapCount - 1u);
            }
        }
        const VsmProjectionData proj = gVsmProjections[level];
        const float3 uvd = vsmProjectWorldToVirtualUvDepth(proj, worldPos);
        if (uvd.x >= 0.0f && uvd.x < 1.0f && uvd.y >= 0.0f && uvd.y < 1.0f && uvd.z > 0.0f && uvd.z <= 1.0f)
        {
            const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
            const uint2 pageCoord = min(uint2(uvd.xy * float(GP_VSM_PAGE_TABLE_DIM)), uint2(maxPage, maxPage));
            const uint flatIdx = proj.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x;
            uint prev = 0u;
            InterlockedOr(gVsmPageTable[flatIdx], GP_VSM_PAGE_FLAG_REQUESTED, prev);
        }
    }

    // 2. Spot and point-face VSMs (`clipmapCount .. totalVsmCount - 1`).
    for (uint v = clipmapCount; v < uMarkParams.w; ++v)
    {
        const VsmProjectionData proj = gVsmProjections[v];
        const float3 uvd = vsmProjectWorldToVirtualUvDepth(proj, worldPos);
        if (uvd.x >= 0.0f && uvd.x < 1.0f && uvd.y >= 0.0f && uvd.y < 1.0f && uvd.z > 0.0f && uvd.z <= 1.0f)
        {
            const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
            const uint2 pageCoord = min(uint2(uvd.xy * float(GP_VSM_PAGE_TABLE_DIM)), uint2(maxPage, maxPage));
            const uint flatIdx = proj.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x;
            uint prev = 0u;
            InterlockedOr(gVsmPageTable[flatIdx], GP_VSM_PAGE_FLAG_REQUESTED, prev);
        }
    }
}
