// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer packing and debug-color helpers (mirror of `renderer/public/VisibilityBuffer.hpp`).
// Hardware rasterization writes a 32-bit `R32_UINT` visibility ID paired with Reverse-Z `D32_Float` depth:
//   bits [0..6]  : cluster-local triangle ID (`0..127`, covering `GP_MAX_MESHLET_TRIANGLES = 124`)
//   bits [7..31] : `visibleClusterSlot + 1` (`0` reserved for empty / sky pixels)
// Resolving `gVisibleClusters[visibleClusterSlot]` recovers the full 32-bit `(instanceIndex, meshletIndex, materialIndex)`.

#ifndef GP_VISIBILITY_BUFFER_HLSLI
#define GP_VISIBILITY_BUFFER_HLSLI

#define GP_VISBUFFER_EMPTY_ID          0u
#define GP_VISBUFFER_TRIANGLE_ID_BITS  7u
#define GP_VISBUFFER_TRIANGLE_ID_MASK  0x7Fu
#define GP_VISBUFFER_MAX_TRIANGLE_ID   127u
#define GP_VISBUFFER_MAX_CLUSTER_SLOT  33554430u

#define GP_VIS_SHADE_TILE_SIZE         8u
#define GP_VIS_SHADING_MODEL_SKY       0u
#define GP_VIS_SHADING_MODEL_STANDARD  1u
#define GP_VIS_SHADING_MODEL_EMISSIVE  2u
#define GP_VIS_SHADING_MODEL_EXTENDED  3u
#define GP_VIS_SHADING_MODEL_COUNT     4u

// Runtime routing bit stored in the high 16 bits of `VisibleCluster::flags` (`ClusterCulling.hpp`, RND-1101).
#define GP_VISIBLE_CLUSTER_FLAG_SW_RASTER (1u << 16u)
#define GP_VISIBLE_CLUSTER_LOD_SHIFT      20u
#define GP_VISIBLE_CLUSTER_LOD_MASK       0xFu

uint packVisTileCoord(uint tileX, uint tileY)
{
    return (tileY << 16u) | (tileX & 0xFFFFu);
}

uint2 unpackVisTileCoord(uint packedTile)
{
    return uint2(packedTile & 0xFFFFu, packedTile >> 16u);
}

uint classifyVisMaterialModel(uint materialFlags)
{
    // Mirrors `GpuMaterialFlags` (`GP_MATERIAL_FLAG_HAS_EMISSIVE = 4`, `TRANSMISSION = 8`, `CLEARCOAT = 16`).
    if ((materialFlags & 24u) != 0u)
    {
        return GP_VIS_SHADING_MODEL_EXTENDED;
    }
    if ((materialFlags & 4u) != 0u)
    {
        return GP_VIS_SHADING_MODEL_EMISSIVE;
    }
    return GP_VIS_SHADING_MODEL_STANDARD;
}

uint packVisBufferId(uint visibleClusterSlot, uint triangleId)
{
    if (visibleClusterSlot > GP_VISBUFFER_MAX_CLUSTER_SLOT || triangleId > GP_VISBUFFER_MAX_TRIANGLE_ID)
    {
        return GP_VISBUFFER_EMPTY_ID;
    }
    return ((visibleClusterSlot + 1u) << GP_VISBUFFER_TRIANGLE_ID_BITS) | (triangleId & GP_VISBUFFER_TRIANGLE_ID_MASK);
}

bool isVisBufferValid(uint visId)
{
    return (visId >> GP_VISBUFFER_TRIANGLE_ID_BITS) != 0u;
}

uint unpackVisBufferClusterSlot(uint visId)
{
    return (visId >> GP_VISBUFFER_TRIANGLE_ID_BITS) - 1u;
}

uint unpackVisBufferTriangleId(uint visId)
{
    return visId & GP_VISBUFFER_TRIANGLE_ID_MASK;
}

#ifdef GP_VISBUFFER_ENABLE_INT64
uint64_t packVisBuffer64(uint depthBits, uint visId)
{
    return (uint64_t(depthBits) << 32u) | uint64_t(visId);
}

uint unpackVisBuffer64DepthBits(uint64_t packed64)
{
    return uint(packed64 >> 32u);
}

uint unpackVisBuffer64Id(uint64_t packed64)
{
    return uint(packed64 & 0xFFFFFFFFull);
}
#endif // GP_VISBUFFER_ENABLE_INT64

// Deterministic high-contrast sRGB debug color for visualizing integer ClusterID / TriangleID values.
float3 visBufferHashColor(uint id)
{
    uint h = id * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;

    const float hue = float(h & 0xFFFFu) / 65535.0f;
    const float sat = 0.65f + 0.30f * (float((h >> 16u) & 0xFFu) / 255.0f);
    const float val = 0.55f + 0.40f * (float((h >> 24u) & 0xFFu) / 255.0f);

    const float3 rgb = saturate(abs(frac(hue + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
    return val * lerp(float3(1.0f, 1.0f, 1.0f), rgb, sat);
}

#endif // GP_VISIBILITY_BUFFER_HLSLI
