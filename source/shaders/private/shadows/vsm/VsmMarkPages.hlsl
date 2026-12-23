// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map screen-space page marking pass (P4.2):
//   - `clearRequestedCS` (`GP_VSM_ENTRY_CLEAR_REQUESTED`): clears per-frame `GP_VSM_PAGE_FLAG_REQUESTED` bits in
//     `gVsmPageTable` so marking runs purely on the GPU without a CPU stall.
//   - `mainCS`: reconstructs world position and screen-space derivative footprint from Reverse-Z Visibility Buffer /
//     Scene depth (`gSceneDepth`), selects the directional clipmap level (and local-light mip) from the pixel's
//     world-space derivative, atomically marks the projected `(pageX, pageY)` entry in `gVsmPageTable`, counts unique
//     marked pages in `gOutMarkStats`, and writes a per-pixel visualization code into `gOutMarkedPageVis`.

#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

#ifdef GP_VSM_ENTRY_CLEAR_REQUESTED

uint4 uClearParams;   // x: pageEntryCount.

[[vk::binding(1)]] RWStructuredBuffer<uint> gVsmPageTable;

[numthreads(64, 1, 1)]
void clearRequestedCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uClearParams.x)
    {
        return;
    }
    gVsmPageTable[dtid.x] &= ~GP_VSM_PAGE_FLAG_REQUESTED;
}

#else

float4x4 uInvViewProj;
float4 uCameraPos;    // xyz: camera world pos, w: base clipmap half-extent.
uint4 uMarkParams;    // x: depth width, y: depth height, z: clipmap count, w: total VSM count.

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] StructuredBuffer<VsmProjectionData> gVsmProjections;
[[vk::binding(3)]] RWStructuredBuffer<uint> gVsmPageTable;
[[vk::binding(4)]] RWTexture2D<uint> gOutMarkedPageVis;
[[vk::binding(5)]] RWStructuredBuffer<uint> gOutMarkStats;

float3 reconstructVsmWorldPos(float2 pixelCenter, float2 invRenderSize, float depth)
{
    const float2 uv = pixelCenter * invRenderSize;
    const float4 clipPos = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f);
    const float4 worldH = mul(uInvViewProj, clipPos);
    const float invW = (abs(worldH.w) > 1.0e-6f) ? (1.0f / worldH.w) : 1.0f;
    return worldH.xyz * invW;
}

/// Requests the page of clipmap `level` at `uv`, adds it once per frame to the CPU feedback list, and returns its place.
uint2 requestClipmapPage(VsmProjectionData proj, uint level, float2 uv)
{
    const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
    const uint2 pageCoord = min(uint2(saturate(uv) * float(GP_VSM_PAGE_TABLE_DIM)), uint2(maxPage, maxPage));
    const uint flatIdx = proj.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x;
    uint prev = 0u;
    InterlockedOr(gVsmPageTable[flatIdx], GP_VSM_PAGE_FLAG_REQUESTED, prev);
    if ((prev & GP_VSM_PAGE_FLAG_REQUESTED) == 0u)
    {
        uint uniqueSlot = 0u;
        InterlockedAdd(gOutMarkStats[0], 1u, uniqueSlot);
        uint statsLen = 0u;
        uint statsStride = 0u;
        gOutMarkStats.GetDimensions(statsLen, statsStride);
        if (8u + uniqueSlot < statsLen)
        {
            gOutMarkStats[8u + uniqueSlot] = packVsmMarkedPageVis(level, level, pageCoord);
        }
        if (level < 4u)
        {
            uint ignored = 0u;
            InterlockedAdd(gOutMarkStats[4u + level], 1u, ignored);
        }
    }
    return pageCoord;
}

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
        gOutMarkedPageVis[dtid.xy] = 0u;
        return;
    }

    const float2 renderSize = float2(float(uMarkParams.x), float(uMarkParams.y));
    const float2 invRenderSize = 1.0f / renderSize;
    const float2 centerPx = float2(dtid.xy) + 0.5f;
    const float3 worldPos = reconstructVsmWorldPos(centerPx, invRenderSize, depth);

    // Estimate the pixel's world-space footprint via finite differences against right/bottom neighbors.
    // At silhouette edges (neighbor is sky or has a large depth jump), fall back to the constant-depth pixel span
    // so silhouettes never artificially force coarse clipmap levels.
    const uint2 rightPx = uint2(min(dtid.x + 1u, uMarkParams.x - 1u), dtid.y);
    const uint2 downPx = uint2(dtid.x, min(dtid.y + 1u, uMarkParams.y - 1u));
    const float depthRight = gSceneDepth.Load(int3(rightPx, 0));
    const float depthDown = gSceneDepth.Load(int3(downPx, 0));

    const float3 worldRightFlat = reconstructVsmWorldPos(centerPx + float2(1.0f, 0.0f), invRenderSize, depth);
    const float3 worldDownFlat = reconstructVsmWorldPos(centerPx + float2(0.0f, 1.0f), invRenderSize, depth);
    const float3 dxFlatVec = worldRightFlat - worldPos;
    const float3 dyFlatVec = worldDownFlat - worldPos;
    const float dxFlat = length(dxFlatVec);
    const float dyFlat = length(dyFlatVec);

    float3 dxVec = dxFlatVec;
    float dx = dxFlat;
    if (depthRight > 0.0f && rightPx.x != dtid.x)
    {
        const float3 worldRight = reconstructVsmWorldPos(float2(rightPx) + 0.5f, invRenderSize, depthRight);
        const float3 candidateVec = worldRight - worldPos;
        const float candidateLen = length(candidateVec);
        if (candidateLen <= dxFlat * 4.0f)
        {
            dxVec = candidateVec;
            dx = candidateLen;
        }
    }

    float3 dyVec = dyFlatVec;
    float dy = dyFlat;
    if (depthDown > 0.0f && downPx.y != dtid.y)
    {
        const float3 worldDown = reconstructVsmWorldPos(float2(downPx) + 0.5f, invRenderSize, depthDown);
        const float3 candidateVec = worldDown - worldPos;
        const float candidateLen = length(candidateVec);
        if (candidateLen <= dyFlat * 4.0f)
        {
            dyVec = candidateVec;
            dy = candidateLen;
        }
    }

    const float pixelFootprintWorld = max(dx, dy);
    uint visPacked = 0u;

    // 1. Directional sun clipmap selection from screen-space derivative footprint, advancing if outside bounds.
    const uint clipmapCount = uMarkParams.z;
    if (clipmapCount > 0u)
    {
        uint level = vsmSelectClipmapLevelFromFootprint(pixelFootprintWorld, uCameraPos.w, clipmapCount);
        for (uint attempt = level; attempt < clipmapCount; ++attempt)
        {
            const VsmProjectionData proj = gVsmProjections[attempt];
            const float3 uvd = vsmProjectWorldToVirtualUvDepth(proj, worldPos);
            if (uvd.x >= 0.0f && uvd.x < 1.0f && uvd.y >= 0.0f && uvd.y < 1.0f && uvd.z > 0.0f && uvd.z <= 1.0f)
            {
                const uint2 pageCoord = requestClipmapPage(proj, attempt, uvd.xy);
                // The coarsest level covers every surface with few pages: it is read while a finer page is not drawn.
                if (attempt + 1u < clipmapCount)
                {
                    const VsmProjectionData coarsest = gVsmProjections[clipmapCount - 1u];
                    requestClipmapPage(
                        coarsest, clipmapCount - 1u, vsmProjectWorldToVirtualUvDepth(coarsest, worldPos).xy
                    );
                }
                uint ignoredPixels = 0u;
                InterlockedAdd(gOutMarkStats[1], 1u, ignoredPixels);
                visPacked = packVsmMarkedPageVis(attempt, attempt, pageCoord);
                break;
            }
        }
    }

    // 2. Spot and point-face VSMs (`clipmapCount .. totalVsmCount - 1`), selecting mip from projected UV derivative.
    for (uint v = clipmapCount; v < uMarkParams.w; ++v)
    {
        const VsmProjectionData proj = gVsmProjections[v];
        const float3 uvd = vsmProjectWorldToVirtualUvDepth(proj, worldPos);
        if (uvd.x >= 0.0f && uvd.x < 1.0f && uvd.y >= 0.0f && uvd.y < 1.0f && uvd.z > 0.0f && uvd.z <= 1.0f)
        {
            const float3 uvdX = vsmProjectWorldToVirtualUvDepth(proj, worldPos + dxVec);
            const float3 uvdY = vsmProjectWorldToVirtualUvDepth(proj, worldPos + dyVec);
            const float texelDeriv = max(
                length((uvdX.xy - uvd.xy) * float(GP_VSM_VIRTUAL_RES)),
                length((uvdY.xy - uvd.xy) * float(GP_VSM_VIRTUAL_RES))
            );
            const uint mipLevel = min(uint(max(floor(log2(max(texelDeriv, 1.0f))), 0.0f)), GP_VSM_MAX_MIP_LEVELS - 1u);
            const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
            const uint2 pageCoord = min(uint2(uvd.xy * float(GP_VSM_PAGE_TABLE_DIM)), uint2(maxPage, maxPage));
            const uint flatIdx = proj.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x;
            uint prev = 0u;
            InterlockedOr(gVsmPageTable[flatIdx], GP_VSM_PAGE_FLAG_REQUESTED, prev);
            if ((prev & GP_VSM_PAGE_FLAG_REQUESTED) == 0u)
            {
                uint ignored = 0u;
                InterlockedAdd(gOutMarkStats[0], 1u, ignored);
            }
            if (visPacked == 0u)
            {
                visPacked = packVsmMarkedPageVis(v, mipLevel, pageCoord);
            }
        }
    }

    gOutMarkedPageVis[dtid.xy] = visPacked;
}

#endif
