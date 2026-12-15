// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::renderer
{

/// @brief Maximum number of nested 3D clipmap cascade levels supported by `Clipmap3D`.
inline constexpr UInt32 kClipmap3DMaxLevels = 8u;

/// @brief Maximum number of disjoint update slabs emitted for one clipmap level on a scroll update (one per axis).
inline constexpr UInt32 kClipmap3DMaxUpdateSlabs = 3u;

/// @brief Sentinel returned by `Clipmap3D::selectLevel()` when a world point lies outside every clipmap level.
inline constexpr UInt32 kClipmap3DInvalidLevel = kClipmap3DMaxLevels;

/// @brief Configuration for a multi-level 3D toroidal clipmap volume.
/// @details Reused without duplication by Global SDF clipmaps (P5.3), the world radiance cache (P6.2), and the
///          translucency GI volume (P6.4). Each level `L` covers `[-halfExtent, +halfExtent]^3` around the snapped
///          focus position with `halfExtent(L) = level0HalfExtent * extentScale^L`.
struct Clipmap3DDesc
{
    /// @brief Voxels per axis in each clipmap level (must be `>= 2`; even values keep the snapped center on a voxel
    ///        boundary).
    UInt32 resolution{ 64u };

    /// @brief Scroll snapping quantum in voxels (e.g. `1` for voxel-snapped volumes, `8` for brick/page-snapped SDFs).
    ///        Clamped to `[1, resolution]`.
    UInt32 snapGranularity{ 1u };

    /// @brief Number of nested clipmap levels (`[1, kClipmap3DMaxLevels]`).
    UInt32 levelCount{ 4u };

    /// @brief World-space half-extent of level 0 (`> 0`).
    Float32 level0HalfExtent{ 16.0f };

    /// @brief Geometric extent multiplier between consecutive levels (default `2.0` = x2 extent per level).
    Float32 extentScale{ 2.0f };
};

/// @brief One axis-aligned voxel slab to regenerate in a 3D clipmap level.
/// @details Logical coordinates `[minVoxel, maxVoxel)` are in `[0, resolution]` relative to the level's current
///          minimum corner; map each logical voxel to its physical 3D texture coordinate with
///          `Clipmap3D::logicalToPhysical()` or `clipmapLogicalToPhysical()` in `Clipmap3D.hlsli`.
struct Clipmap3DUpdateSlab
{
    /// @brief Inclusive logical minimum voxel `(x, y, z)` in `[0, resolution)`.
    UInt32 minVoxel[3]{};

    /// @brief Exclusive logical maximum voxel `(x, y, z)` in `[1, resolution]`.
    UInt32 maxVoxel[3]{};

    /// @brief World-space minimum corner `(x, y, z)` of this slab.
    Float32 worldMin[3]{};

    /// @brief World-space maximum corner `(x, y, z)` of this slab.
    Float32 worldMax[3]{};

    /// @brief True when this slab covers the entire `[0, resolution)^3` level volume.
    bool isFullUpdate{ false };

    /// @brief Returns the number of voxels inside this slab.
    /// @return `(maxX - minX) * (maxY - minY) * (maxZ - minZ)`, or `0` if empty.
    [[nodiscard]] constexpr UInt64 getVoxelCount() const noexcept
    {
        if (maxVoxel[0] <= minVoxel[0] || maxVoxel[1] <= minVoxel[1] || maxVoxel[2] <= minVoxel[2])
        {
            return 0ULL;
        }
        return static_cast<UInt64>(maxVoxel[0] - minVoxel[0]) * static_cast<UInt64>(maxVoxel[1] - minVoxel[1]) *
               static_cast<UInt64>(maxVoxel[2] - minVoxel[2]);
    }
};

/// @brief GPU-visible per-level toroidal clipmap parameters (64 bytes, mirrors `Clipmap3DLevelParams` in
///        `Clipmap3D.hlsli`).
struct Clipmap3DLevelGpuData
{
    /// @brief `xyz` = snapped world-space center, `w` = level world-space half-extent.
    Float32 centerAndHalfExtent[4]{};

    /// @brief `x` = voxel size, `y` = `1 / voxelSize`, `z` = `1 / (2 * halfExtent)`, `w` = float(resolution).
    Float32 voxelSizeAndInvExtent[4]{};

    /// @brief `xyz` = wrapped toroidal origin in `[0, resolution)`, `w` = integer resolution.
    Int32 toroidalOrigin[4]{};

    /// @brief `xyz` = precomputed `(toroidalOrigin * voxelSize - originWorld) / (2 * halfExtent)` for single-FMA
    ///        toroidal UVW evaluation (`frac(worldPos * invSize + worldToUvAdd)`), `w` = unused (`0`).
    Float32 worldToUvAdd[4]{};
};

static_assert(sizeof(Clipmap3DLevelGpuData) == 64u, "Clipmap3DLevelGpuData must match Clipmap3DLevelParams (64 B).");

/// @brief Per-level update record produced by `Clipmap3D::update()`.
struct Clipmap3DLevelUpdate
{
    /// @brief Zero-based clipmap level index.
    UInt32 levelIndex{ 0u };

    /// @brief Signed voxel scroll delta `(newOrigin - oldOrigin)` along `(x, y, z)`.
    Int64 scrollDeltaVoxels[3]{};

    /// @brief True on first update, after `reset()`, or when `|scrollDelta| >= resolution` on any axis.
    bool isFullUpdate{ false };

    /// @brief Number of valid non-overlapping update slabs in `slabs` (`0 .. kClipmap3DMaxUpdateSlabs`).
    UInt32 slabCount{ 0u };

    /// @brief Disjoint logical voxel slabs covering the exact newly exposed volume.
    Clipmap3DUpdateSlab slabs[kClipmap3DMaxUpdateSlabs]{};

    /// @brief Total voxels touched by `slabs[0 .. slabCount - 1]` this frame.
    UInt64 updatedVoxelCount{ 0ULL };

    /// @brief Total voxels in the full level (`resolution^3`).
    UInt64 totalVoxelCount{ 0ULL };
};

/// @brief Aggregate telemetry across all levels from the most recent `Clipmap3D::update()`.
struct Clipmap3DStats
{
    /// @brief Active clipmap level count.
    UInt32 levelCount{ 0u };

    /// @brief Number of levels that required a full-volume rebuild on the last update.
    UInt32 fullUpdateLevelCount{ 0u };

    /// @brief Number of levels that performed a partial slab scroll update on the last update.
    UInt32 partialUpdateLevelCount{ 0u };

    /// @brief Number of levels that remained stationary (0 voxels touched) on the last update.
    UInt32 stationaryLevelCount{ 0u };

    /// @brief Total number of update slabs emitted across all levels on the last update.
    UInt32 totalSlabsThisFrame{ 0u };

    /// @brief Total voxels touched across all levels on the last update.
    UInt64 updatedVoxelsThisFrame{ 0ULL };

    /// @brief Total voxels across all active levels (`levelCount * resolution^3`).
    UInt64 totalVoxelsAcrossLevels{ 0ULL };
};

}   // namespace gp::renderer
