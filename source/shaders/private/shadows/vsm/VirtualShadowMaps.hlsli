// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Maps (VSM) shared GPU contract (mirroring `shadows/vsm/VsmTypes.hpp`).

#ifndef GP_VIRTUAL_SHADOW_MAPS_HLSLI
#define GP_VIRTUAL_SHADOW_MAPS_HLSLI

#define GP_VSM_VIRTUAL_RES 16384u
#define GP_VSM_LOG2_PAGE_SIZE 7u
#define GP_VSM_PAGE_SIZE 128u
#define GP_VSM_PAGE_TABLE_DIM 128u
#define GP_VSM_PAGES_PER_MAP 16384u
#define GP_VSM_MAX_MIP_LEVELS 8u
#define GP_VSM_UNMAPPED_PHYSICAL_PAGE 0xFFFFu

#define GP_VSM_PHYSICAL_SLICE_DYNAMIC 0u
#define GP_VSM_PHYSICAL_SLICE_STATIC 1u

#define GP_VSM_MARKED_VIS_VALID_BIT (1u << 31u)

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

/// A page of the pool may wait to be drawn again; only a cached one holds the shadows of its current place.
bool isVsmPageReadable(uint entry)
{
    return (entry & (GP_VSM_PAGE_FLAG_ALLOCATED | GP_VSM_PAGE_FLAG_CACHED)) ==
           (GP_VSM_PAGE_FLAG_ALLOCATED | GP_VSM_PAGE_FLAG_CACHED);
}

/// Packs a marked virtual page and its selected clipmap/mip level into one `R32_UInt` debug texel.
uint packVsmMarkedPageVis(uint vsmId, uint level, uint2 pageCoord)
{
    return GP_VSM_MARKED_VIS_VALID_BIT | ((vsmId & 0xFFu) << 18u) | ((level & 0xFu) << 14u) |
           ((pageCoord.y & 0x7Fu) << 7u) | (pageCoord.x & 0x7Fu);
}

bool isVsmMarkedPageVisValid(uint packed)
{
    return (packed & GP_VSM_MARKED_VIS_VALID_BIT) != 0u;
}

uint2 unpackVsmMarkedPageCoord(uint packed)
{
    return uint2(packed & 0x7Fu, (packed >> 7u) & 0x7Fu);
}

uint unpackVsmMarkedPageLevel(uint packed)
{
    return (packed >> 14u) & 0xFu;
}

uint unpackVsmMarkedPageVsmId(uint packed)
{
    return (packed >> 18u) & 0xFFu;
}

/// Selects the directional clipmap level matching a pixel's world-space derivative footprint.
uint vsmSelectClipmapLevelFromFootprint(float pixelFootprintWorld, float baseHalfExtent, uint clipmapCount)
{
    if (clipmapCount <= 1u)
    {
        return 0u;
    }
    const float clampedExtent = max(baseHalfExtent, 0.5f);
    const float texelWorldSize0 = (2.0f * clampedExtent) / float(GP_VSM_VIRTUAL_RES);
    const float ratio = max(pixelFootprintWorld / texelWorldSize0, 1.0f);
    const uint level = uint(max(floor(log2(ratio)), 0.0f));
    return min(level, clipmapCount - 1u);
}

/// Computes the 3D texel coordinate `(x, y, slice)` inside `VSM.PhysicalPagePool` (`Texture2DArray<uint>`).
uint3 vsmPhysicalPageTexelCoord(uint physicalPageIndex, uint2 localTexel, uint atlasPagesX, uint sliceIndex)
{
    const uint pageX = physicalPageIndex % atlasPagesX;
    const uint pageY = physicalPageIndex / atlasPagesX;
    return uint3(pageX * GP_VSM_PAGE_SIZE + localTexel.x, pageY * GP_VSM_PAGE_SIZE + localTexel.y, sliceIndex);
}

/// Projects `worldPos` into VSM virtual UV `[0, 1]^2` and Reverse-Z depth `[0, 1]`.
float3 vsmProjectWorldToVirtualUvDepth(VsmProjectionData proj, float3 worldPos)
{
    const float4 clip = mul(proj.viewProj, float4(worldPos, 1.0f));
    const float invW = (abs(clip.w) > 1.0e-6f) ? (1.0f / clip.w) : 1.0f;
    const float3 ndc = clip.xyz * invW;
    return float3(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f, ndc.z);
}

/// Samples a Reverse-Z shadow visibility factor (`1.0` lit, `0.0` shadowed) from the physical VSM `Texture2DArray` pool.
float vsmSamplePhysicalShadow(
    StructuredBuffer<uint> pageTable,
    Texture2DArray<uint> physicalPagePool,
    uint atlasPagesX,
    uint sliceIndex,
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
    const uint3 poolCoord = vsmPhysicalPageTexelCoord(physPage, localTexel, atlasPagesX, sliceIndex);
    const float storedDepth = asfloat(physicalPagePool.Load(int4(int3(poolCoord), 0)));
    // Reverse-Z: closer to light = larger depth. Lit iff receiver depth >= stored occluder depth - bias.
    return (uvd.z + depthBias >= storedDepth) ? 1.0f : 0.0f;
}

/// Samples the nearest (maximum Reverse-Z) physical depth across dynamic and static slices at `virtualUv`.
/// Returns `0.0` (far plane / unoccluded) when `virtualUv` is out of bounds or lands in an unmapped page.
float vsmSamplePhysicalDepthCombined(
    StructuredBuffer<uint> pageTable,
    Texture2DArray<uint> physicalPagePool,
    uint atlasPagesX,
    uint sliceCount,
    VsmProjectionData proj,
    float2 virtualUv
)
{
    if (virtualUv.x < 0.0f || virtualUv.x >= 1.0f || virtualUv.y < 0.0f || virtualUv.y >= 1.0f)
    {
        return 0.0f;
    }

    const float2 virtualTexel = virtualUv * float(GP_VSM_VIRTUAL_RES);
    const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
    const uint2 pageCoord = min(uint2(virtualTexel) / GP_VSM_PAGE_SIZE, uint2(maxPage, maxPage));
    const uint entry = pageTable[proj.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x];
    if (!isVsmPageAllocated(entry))
    {
        return 0.0f;
    }

    const uint physPage = unpackVsmPhysicalPage(entry);
    const uint2 localTexel = uint2(virtualTexel) % GP_VSM_PAGE_SIZE;
    const uint3 dynCoord = vsmPhysicalPageTexelCoord(physPage, localTexel, atlasPagesX, GP_VSM_PHYSICAL_SLICE_DYNAMIC);
    float nearestDepth = asfloat(physicalPagePool.Load(int4(int3(dynCoord), 0)));
    if (sliceCount > 1u)
    {
        const uint3 staticCoord =
            vsmPhysicalPageTexelCoord(physPage, localTexel, atlasPagesX, GP_VSM_PHYSICAL_SLICE_STATIC);
        const float staticDepth = asfloat(physicalPagePool.Load(int4(int3(staticCoord), 0)));
        nearestDepth = max(nearestDepth, staticDepth);
    }
    return nearestDepth;
}

#endif
