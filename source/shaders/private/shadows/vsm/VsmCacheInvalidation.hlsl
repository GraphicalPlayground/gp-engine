// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map GPU cache invalidation (P4.5):
//   Projects previous-frame and current-frame bounding spheres of dirty `GpuScene` instances into every active VSM
//   and atomically clears `GP_VSM_PAGE_FLAG_CACHED` while setting `GP_VSM_PAGE_FLAG_DIRTY_DYNAMIC` (for dynamic
//   casters, preserving cached static slices) or `GP_VSM_PAGE_FLAG_DIRTY_STATIC` (for static casters).

#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

static const uint GP_VSM_INSTANCE_FLAG_CAST_SHADOWS = 1u << 0u;
static const uint GP_VSM_INSTANCE_FLAG_DYNAMIC = 1u << 1u;

struct VsmInvalidationBounds
{
    float4 prevBounds;   // xyz: center, w: radius (0 if newly added).
    float4 currBounds;   // xyz: center, w: radius (0 if removed).
    uint drawSlot;
    uint flags;          // RenderInstanceFlags (CastShadows | Dynamic).
    uint reserved0;
    uint reserved1;
};

uint4 uInvalidationParams;   // x: recordCount, y: vsmCount, z: 0, w: 0.

[[vk::binding(1)]] StructuredBuffer<VsmInvalidationBounds> gDirtyBounds;
[[vk::binding(2)]] StructuredBuffer<VsmProjectionData> gVsmProjections;
[[vk::binding(3)]] RWStructuredBuffer<uint> gVsmPageTable;

void invalidateSphereInVsm(float4 sphere, uint vsmId, uint dirtyBit)
{
    if (sphere.w <= 0.0f)
    {
        return;
    }

    const VsmProjectionData proj = gVsmProjections[vsmId];
    const float3 bMin = sphere.xyz - sphere.www;
    const float3 bMax = sphere.xyz + sphere.www;

    float minU = 2.0f;
    float maxU = -1.0f;
    float minV = 2.0f;
    float maxV = -1.0f;

    [unroll]
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 p = float3(
            (corner & 1u) != 0u ? bMax.x : bMin.x,
            (corner & 2u) != 0u ? bMax.y : bMin.y,
            (corner & 4u) != 0u ? bMax.z : bMin.z
        );
        const float4 clip = mul(proj.viewProj, float4(p, 1.0f));
        const float invW = (abs(clip.w) > 1e-6f) ? rcp(clip.w) : 1.0f;
        const float u = (clip.x * invW) * 0.5f + 0.5f;
        const float v = 0.5f - (clip.y * invW) * 0.5f;
        minU = min(minU, u);
        maxU = max(maxU, u);
        minV = min(minV, v);
        maxV = max(maxV, v);
    }

    if (maxU < 0.0f || minU > 1.0f || maxV < 0.0f || minV > 1.0f)
    {
        return;
    }

    const uint px0 = uint(clamp(floor(minU * float(GP_VSM_PAGE_TABLE_DIM)), 0.0f, float(GP_VSM_PAGE_TABLE_DIM - 1u)));
    const uint px1 = uint(clamp(floor(maxU * float(GP_VSM_PAGE_TABLE_DIM)), 0.0f, float(GP_VSM_PAGE_TABLE_DIM - 1u)));
    const uint py0 = uint(clamp(floor(minV * float(GP_VSM_PAGE_TABLE_DIM)), 0.0f, float(GP_VSM_PAGE_TABLE_DIM - 1u)));
    const uint py1 = uint(clamp(floor(maxV * float(GP_VSM_PAGE_TABLE_DIM)), 0.0f, float(GP_VSM_PAGE_TABLE_DIM - 1u)));

    const uint base = proj.pageTableOffset;
    const uint clearCachedMask = ~GP_VSM_PAGE_FLAG_CACHED;
    for (uint py = py0; py <= py1; ++py)
    {
        for (uint px = px0; px <= px1; ++px)
        {
            const uint flatIdx = base + py * GP_VSM_PAGE_TABLE_DIM + px;
            const uint entry = gVsmPageTable[flatIdx];
            if ((entry & GP_VSM_PAGE_FLAG_ALLOCATED) != 0u)
            {
                uint ignored = 0u;
                InterlockedAnd(gVsmPageTable[flatIdx], clearCachedMask, ignored);
                InterlockedOr(gVsmPageTable[flatIdx], dirtyBit, ignored);
            }
        }
    }
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint recordCount = uInvalidationParams.x;
    const uint vsmCount = uInvalidationParams.y;
    const uint totalWork = recordCount * vsmCount;
    if (dtid.x >= totalWork || vsmCount == 0u)
    {
        return;
    }

    const uint recIdx = dtid.x / vsmCount;
    const uint vsmId = dtid.x - recIdx * vsmCount;
    const VsmInvalidationBounds rec = gDirtyBounds[recIdx];
    if ((rec.flags & GP_VSM_INSTANCE_FLAG_CAST_SHADOWS) == 0u)
    {
        return;
    }

    const uint dirtyBit =
        ((rec.flags & GP_VSM_INSTANCE_FLAG_DYNAMIC) != 0u) ? GP_VSM_PAGE_FLAG_DIRTY_DYNAMIC : GP_VSM_PAGE_FLAG_DIRTY_STATIC;
    invalidateSphereInVsm(rec.prevBounds, vsmId, dirtyBit);
    invalidateSphereInVsm(rec.currBounds, vsmId, dirtyBit);
}
