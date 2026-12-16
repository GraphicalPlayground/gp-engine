// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU records for hierarchical spatial-hash scene culling. Mirrors `rendercore/public/culling/SpatialHashLayouts.hpp`
// byte for byte; change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/culling/SpatialHashLayouts.hlsli"`.

#pragma once

#define GP_SPATIAL_HASH_CELL_BLOCK_DIM_LOG2     3u
#define GP_SPATIAL_HASH_CELL_BLOCK_DIM          8u
#define GP_SPATIAL_HASH_CELLS_PER_BLOCK         512u
#define GP_SPATIAL_HASH_COARSE_MASK_DIM_LOG2    2u
#define GP_SPATIAL_HASH_COARSE_MASK_DIM         4u
#define GP_SPATIAL_HASH_MAX_INSTANCES_PER_CHUNK 64u
#define GP_SPATIAL_HASH_CHUNK_FLAG_DYNAMIC      1u
#define GP_SPATIAL_HASH_VOLUME_FLAG_SPHERE_ONLY 1u
#define GP_SPATIAL_HASH_INVALID_OFFSET          0xFFFFFFFFu

/// One active `8^3` spatial-hash block (32 bytes, std430).
struct SpatialHashCellBlock
{
    int3 blockCoord;          // Signed 3D block coordinate at `level + 3`.
    int level;                // Cell mip level (`cellSize = exp2(level)`).
    uint coarseCellMaskLow;   // Low 32 bits of 64-bit `4^3` coarse occupancy mask.
    uint coarseCellMaskHigh;  // High 32 bits of 64-bit `4^3` coarse occupancy mask.
    uint firstCellOffset;     // Base index in `CellHeaderBuffer` (`512` headers per block).
    uint chunkCount;          // Total item chunks active inside this block.
};

/// Header for one cell inside a spatial-hash block (16 bytes, std430).
struct SpatialHashCellHeader
{
    uint firstChunkIndex;     // First chunk in `CellItemChunkBuffer` (static chunks, then dynamic chunks).
    uint staticChunkCount;    // Number of static chunks in this cell.
    uint dynamicChunkCount;   // Number of dynamic chunks in this cell.
    uint totalItemCount;      // Total instance draw slots stored across all chunks in this cell.
};

/// One up-to-64-instance chunk span (16 bytes, std430).
struct SpatialHashItemChunk
{
    uint instanceOffset;      // Start element offset in `InstanceIdListBuffer`.
    uint instanceCount;       // Valid draw-slot count in `[0, 64]`.
    uint cellIndex;           // Global cell index in `CellHeaderBuffer` owning this chunk.
    uint flags;               // Bit 0: `GP_SPATIAL_HASH_CHUNK_FLAG_DYNAMIC`.
};

/// Culling volume for single- or multi-view spatial-hash queries (128 bytes, std430).
struct SpatialHashCullingVolume
{
    float4 frustumPlanes[6];  // Six inward-pointing unit planes `(nx, ny, nz, d)`.
    float4 boundingSphere;    // World-space bounding sphere `(cx, cy, cz, radius)`; `w <= 0` disables sphere test.
    uint viewGroupId;         // Multi-view batch group identifier.
    uint viewIndex;           // Output view index associated with this volume.
    uint flags;               // `GP_SPATIAL_HASH_VOLUME_FLAG_SPHERE_ONLY`.
    uint reserved;            // Explicit 16-byte alignment padding.
};

/// Computes the world-space cell edge length `2^level` for a signed cell level.
float spatialHashGetCellSize(int level)
{
    return exp2(float(level));
}

/// Computes the loose world-space AABB of a spatial-hash block (padded by `+-0.5 * cellSize`).
void spatialHashCalcBlockBounds(int3 blockCoord, int level, out float3 outMin, out float3 outMax)
{
    const float cellSize = spatialHashGetCellSize(level);
    const float blockSize = cellSize * float(GP_SPATIAL_HASH_CELL_BLOCK_DIM);
    const float halfCell = cellSize * 0.5f;
    const float3 origin = float3(blockCoord) * blockSize;
    outMin = origin - float3(halfCell, halfCell, halfCell);
    outMax = origin + float3(blockSize + halfCell, blockSize + halfCell, blockSize + halfCell);
}

/// Decodes a 9-bit Morton cell index `[0, 511]` into local block coordinates `(lx, ly, lz)` in `[0, 7]^3`.
uint3 spatialHashDecodeLocalCellMorton(uint mortonCode)
{
    uint x = mortonCode & 0x09249249u;
    x = (x ^ (x >> 2u)) & 0x030C30C3u;
    x = (x ^ (x >> 4u)) & 0x0300F00Fu;
    uint y = (mortonCode >> 1u) & 0x09249249u;
    y = (y ^ (y >> 2u)) & 0x030C30C3u;
    y = (y ^ (y >> 4u)) & 0x0300F00Fu;
    uint z = (mortonCode >> 2u) & 0x09249249u;
    z = (z ^ (z >> 2u)) & 0x030C30C3u;
    z = (z ^ (z >> 4u)) & 0x0300F00Fu;
    return uint3(x & 7u, y & 7u, z & 7u);
}

/// Computes the loose world-space AABB of one cell inside a block (padded by `+-0.5 * cellSize`).
void spatialHashCalcCellBounds(int3 blockCoord, uint3 localCoord, int level, out float3 outMin, out float3 outMax)
{
    const float cellSize = spatialHashGetCellSize(level);
    const float halfCell = cellSize * 0.5f;
    const int3 cellCoord = blockCoord * int(GP_SPATIAL_HASH_CELL_BLOCK_DIM) + int3(localCoord);
    const float3 origin = float3(cellCoord) * cellSize;
    outMin = origin - float3(halfCell, halfCell, halfCell);
    outMax = origin + float3(cellSize + halfCell, cellSize + halfCell, cellSize + halfCell);
}

/// Tests whether an axis-aligned bounding box intersects a `SpatialHashCullingVolume`.
bool spatialHashIntersectAabbVolume(float3 boxMin, float3 boxMax, SpatialHashCullingVolume volume)
{
    const float3 center = (boxMin + boxMax) * 0.5f;
    const float3 extent = (boxMax - boxMin) * 0.5f;

    if (volume.boundingSphere.w > 0.0f)
    {
        const float3 closest = clamp(volume.boundingSphere.xyz, boxMin, boxMax);
        const float3 delta = closest - volume.boundingSphere.xyz;
        if (dot(delta, delta) > volume.boundingSphere.w * volume.boundingSphere.w)
        {
            return false;
        }
    }

    if ((volume.flags & GP_SPATIAL_HASH_VOLUME_FLAG_SPHERE_ONLY) != 0u)
    {
        return true;
    }

    [unroll]
    for (uint p = 0u; p < 6u; ++p)
    {
        const float4 plane = volume.frustumPlanes[p];
        const float dist = dot(plane.xyz, center) + plane.w;
        const float projRadius = dot(abs(plane.xyz), extent);
        if (dist + projRadius < 0.0f)
        {
            return false;
        }
    }
    return true;
}
