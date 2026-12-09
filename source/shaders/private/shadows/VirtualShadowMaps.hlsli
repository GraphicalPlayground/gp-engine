// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Maps (VSM) shared GPU contract (RND-1204, mirroring `VirtualShadowMaps.hpp`).

#ifndef GP_VIRTUAL_SHADOW_MAPS_HLSLI
#define GP_VIRTUAL_SHADOW_MAPS_HLSLI

#define GP_VSM_VIRTUAL_RES 16384u
#define GP_VSM_PAGE_SIZE 128u
#define GP_VSM_PAGE_TABLE_DIM 128u
#define GP_VSM_PAGES_PER_MAP 16384u
#define GP_VSM_UNMAPPED_PHYSICAL_PAGE 0xFFFFu

#define GP_VSM_PAGE_FLAG_REQUESTED (1u << 16u)
#define GP_VSM_PAGE_FLAG_ALLOCATED (1u << 17u)
#define GP_VSM_PAGE_FLAG_DIRTY_STATIC (1u << 18u)
#define GP_VSM_PAGE_FLAG_DIRTY_DYNAMIC (1u << 19u)
#define GP_VSM_PAGE_FLAG_CACHED (1u << 20u)

struct VsmProjectionData
{
    float4x4 viewProj;
    float4 worldCenterExtent;   // xyz: center, w: halfExtent.
    uint pageTableOffset;
    uint clipmapLevel;
    uint lightType;
    uint lightId;
};

uint packVsmPageEntry(uint physicalPageIndex, uint flags)
{
    return (physicalPageIndex & GP_VSM_UNMAPPED_PHYSICAL_PAGE) | flags;
}

uint unpackVsmPhysicalPage(uint entry)
{
    return entry & GP_VSM_UNMAPPED_PHYSICAL_PAGE;
}

bool isVsmPageAllocated(uint entry)
{
    return (entry & GP_VSM_PAGE_FLAG_ALLOCATED) != 0u;
}

/// Projects `worldPos` into VSM virtual UV `[0, 1]^2` and Reverse-Z depth `[0, 1]`.
float3 vsmProjectWorldToVirtualUvDepth(VsmProjectionData proj, float3 worldPos)
{
    const float4 clip = mul(proj.viewProj, float4(worldPos, 1.0f));
    const float invW = (abs(clip.w) > 1.0e-6f) ? (1.0f / clip.w) : 1.0f;
    const float3 ndc = clip.xyz * invW;
    return float3(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f, ndc.z);
}

/// Samples a Reverse-Z shadow visibility factor (`1.0` lit, `0.0` shadowed) from the physical VSM depth pool.
float vsmSamplePhysicalShadow(
    StructuredBuffer<uint> pageTable,
    StructuredBuffer<uint> physicalDepthPool,
    VsmProjectionData proj,
    float3 worldPos,
    float depthBias
)
{
    const float3 uvd = vsmProjectWorldToVirtualUvDepth(proj, worldPos);
    if (uvd.x < 0.0f || uvd.x >= 1.0f || uvd.y < 0.0f || uvd.y >= 1.0f || uvd.z <= 0.0f || uvd.z >= 1.0f)
    {
        return 1.0f;
    }

    const float2 virtualTexel = uvd.xy * float(GP_VSM_VIRTUAL_RES);
    const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
    const uint2 pageCoord = min(uint2(virtualTexel) / GP_VSM_PAGE_SIZE, uint2(maxPage, maxPage));
    const uint entry = pageTable[proj.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x];
    if (!isVsmPageAllocated(entry))
    {
        return 1.0f;
    }

    const uint physPage = unpackVsmPhysicalPage(entry);
    const uint2 localTexel = uint2(virtualTexel) % GP_VSM_PAGE_SIZE;
    const uint poolIdx = (physPage * GP_VSM_PAGE_SIZE + localTexel.y) * GP_VSM_PAGE_SIZE + localTexel.x;
    const float storedDepth = asfloat(physicalDepthPool[poolIdx]);
    // Reverse-Z: closer to light = larger depth. Lit iff receiver depth >= stored occluder depth - bias.
    return (uvd.z + depthBias >= storedDepth) ? 1.0f : 0.0f;
}

#endif
