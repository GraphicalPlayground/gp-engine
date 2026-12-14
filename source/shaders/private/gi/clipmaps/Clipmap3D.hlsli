// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_CLIPMAP_3D_HLSLI
#define GP_GI_CLIPMAP_3D_HLSLI

/// @brief Maximum nested 3D clipmap cascade levels (mirrors `kClipmap3DMaxLevels` in `Clipmap3DTypes.hpp`).
#define GP_CLIPMAP_3D_MAX_LEVELS 8u

/// @brief GPU-visible per-level toroidal clipmap parameters (64 bytes, mirrors `Clipmap3DLevelGpuData`).
struct Clipmap3DLevelParams
{
    float4 centerAndHalfExtent;     ///< xyz = snapped world center, w = half-extent.
    float4 voxelSizeAndInvExtent;   ///< x = voxelSize, y = invVoxelSize, z = 1 / (2 * halfExtent), w = float(resolution).
    int4 toroidalOrigin;            ///< xyz = wrapped toroidal origin in [0, resolution), w = resolution.
    float4 worldToUvAdd;            ///< xyz = (toroidalOrigin * voxelSize - originWorld) / (2 * halfExtent), w = 0.
};

/// @brief Maps a logical voxel coordinate in `[0, resolution)^3` to its physical toroidal texel coordinate.
uint3 clipmapLogicalToPhysical(Clipmap3DLevelParams level, uint3 logicalVoxel)
{
    uint res = (uint)level.toroidalOrigin.w;
    return ((uint3)level.toroidalOrigin.xyz + logicalVoxel) % res;
}

/// @brief Returns the world-space minimum corner of `level`.
float3 clipmapGetWorldOrigin(Clipmap3DLevelParams level)
{
    return level.centerAndHalfExtent.xyz - level.centerAndHalfExtent.www;
}

/// @brief Returns the world-space center of a logical voxel in `level`.
float3 clipmapLogicalVoxelToWorldCenter(Clipmap3DLevelParams level, uint3 logicalVoxel)
{
    float3 origin = clipmapGetWorldOrigin(level);
    return origin + (float3(logicalVoxel) + 0.5f) * level.voxelSizeAndInvExtent.x;
}

/// @brief Converts a world-space position to its logical voxel index in `[0, resolution)^3`.
/// @return Signed logical voxel coordinate (outside `[0, resolution)` when `worldPos` is outside `level`).
int3 clipmapWorldToLogicalVoxel(Clipmap3DLevelParams level, float3 worldPos)
{
    float3 origin = clipmapGetWorldOrigin(level);
    return int3(floor((worldPos - origin) * level.voxelSizeAndInvExtent.y));
}

/// @brief Converts a world-space position to its wrapped `[0, 1)^3` toroidal UVW coordinate for `Wrap`-mode
///        `Texture3D` hardware trilinear sampling.
float3 clipmapWorldToToroidalUvw(Clipmap3DLevelParams level, float3 worldPos)
{
    return frac(worldPos * level.voxelSizeAndInvExtent.z + level.worldToUvAdd.xyz);
}

/// @brief Returns true when `worldPos` lies inside `level` with at least `marginVoxels` clearance from each face.
bool clipmapContainsWorldPos(Clipmap3DLevelParams level, float3 worldPos, float marginVoxels)
{
    float maxOffset = level.centerAndHalfExtent.w - max(marginVoxels, 0.0f) * level.voxelSizeAndInvExtent.x;
    if (maxOffset <= 0.0f)
    {
        return false;
    }
    float3 delta = abs(worldPos - level.centerAndHalfExtent.xyz);
    return all(delta <= maxOffset.xxx);
}

/// @brief Selects the finest clipmap level in `[0, levelCount)` containing `worldPos` with `marginVoxels` clearance.
/// @return Level index in `[0, levelCount)`, or `GP_CLIPMAP_3D_MAX_LEVELS` when outside every level.
uint clipmapSelectLevel(
    Clipmap3DLevelParams levels[GP_CLIPMAP_3D_MAX_LEVELS],
    uint levelCount,
    float3 worldPos,
    float marginVoxels
)
{
    uint count = min(levelCount, GP_CLIPMAP_3D_MAX_LEVELS);
    for (uint i = 0u; i < count; ++i)
    {
        if (clipmapContainsWorldPos(levels[i], worldPos, marginVoxels))
        {
            return i;
        }
    }
    return GP_CLIPMAP_3D_MAX_LEVELS;
}

#endif   // GP_GI_CLIPMAP_3D_HLSLI
