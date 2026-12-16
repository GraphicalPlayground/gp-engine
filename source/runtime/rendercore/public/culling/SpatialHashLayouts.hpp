// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Log2 of cells per block axis (`2^3 = 8` cells per axis, `8^3 = 512` cells per block).
inline constexpr UInt32 kSpatialHashCellBlockDimLog2 = 3u;

/// @brief Number of cells along each axis of one spatial-hash block (`8`).
inline constexpr UInt32 kSpatialHashCellBlockDim = 1u << kSpatialHashCellBlockDimLog2;

/// @brief Total number of cells inside one `8x8x8` spatial-hash block (`512`).
inline constexpr UInt32 kSpatialHashCellsPerBlock =
    kSpatialHashCellBlockDim * kSpatialHashCellBlockDim * kSpatialHashCellBlockDim;

/// @brief Log2 of the coarse occupancy mask axis (`2^2 = 4`, so `4^3 = 64` bits per block).
inline constexpr UInt32 kSpatialHashCoarseMaskDimLog2 = 2u;

/// @brief Dimension of the coarse occupancy mask along each axis (`4`).
inline constexpr UInt32 kSpatialHashCoarseMaskDim = 1u << kSpatialHashCoarseMaskDimLog2;

/// @brief Maximum number of instance draw slots packed into a single item chunk (`64`).
inline constexpr UInt32 kSpatialHashMaxInstancesPerChunk = 64u;

/// @brief Bitflag on `SpatialHashItemChunkGpu::flags` indicating a dynamic-instance chunk (clear = static).
inline constexpr UInt32 kSpatialHashChunkFlagDynamic = 1u << 0u;

/// @brief Bitflag on `SpatialHashCullingVolumeGpu::flags` indicating sphere-only culling (ignore frustum planes).
inline constexpr UInt32 kSpatialHashVolumeFlagSphereOnly = 1u << 0u;

/// @brief Sentinel offset indicating an unallocated or empty spatial-hash buffer range.
inline constexpr UInt32 kSpatialHashInvalidOffset = 0xFFFFFFFFu;

/// @brief GPU representation of one active `8^3` spatial-hash block (32 bytes, std430).
/// @details Mirrors `SpatialHashCellBlock` in `/Engine/RenderCore/culling/SpatialHashLayouts.hlsli`.
///          Loose block AABB is `[blockCoord * blockSize - 0.5 * cellSize, (blockCoord + 1) * blockSize + 0.5 *
///          cellSize]`, where `cellSize = exp2(level)` and `blockSize = cellSize * 8`.
struct SpatialHashCellBlockGpu
{
public:
    Int32 blockCoord[3]{ 0, 0, 0 };                        ///< Signed 3D block coordinate at `level + 3`.
    Int32 level{ 0 };                                      ///< Cell mip level (`cellSize = 2^level`).
    UInt32 coarseCellMaskLow{ 0u };                        ///< Low 32 bits of the 64-bit `4^3` coarse occupancy mask.
    UInt32 coarseCellMaskHigh{ 0u };                       ///< High 32 bits of the 64-bit `4^3` coarse occupancy mask.
    UInt32 firstCellOffset{ kSpatialHashInvalidOffset };   ///< Base index in `CellHeaderBuffer` (`512` headers/block).
    UInt32 chunkCount{ 0u };                               ///< Total item chunks active inside this block.
};

/// @brief GPU header for one cell inside a spatial-hash block (16 bytes, std430).
/// @details Mirrors `SpatialHashCellHeader` in `/Engine/RenderCore/culling/SpatialHashLayouts.hlsli`.
///          Cells are indexed inside their block via 3D Morton code (`morton3D(lx, ly, lz)` in `[0, 511]`).
struct SpatialHashCellHeaderGpu
{
public:
    UInt32 firstChunkIndex{ kSpatialHashInvalidOffset };   ///< First chunk in `CellItemChunkBuffer` (static, then dyn).
    UInt32 staticChunkCount{ 0u };                         ///< Number of static 64-instance chunks in this cell.
    UInt32 dynamicChunkCount{ 0u };                        ///< Number of dynamic 64-instance chunks in this cell.
    UInt32 totalItemCount{ 0u };                           ///< Total instance draw slots stored across all chunks.
};

/// @brief GPU descriptor for one up-to-64-instance chunk span (16 bytes, std430).
/// @details Mirrors `SpatialHashItemChunk` in `/Engine/RenderCore/culling/SpatialHashLayouts.hlsli`.
struct SpatialHashItemChunkGpu
{
public:
    UInt32 instanceOffset{ 0u };   ///< Start element offset in `InstanceIdListBuffer`.
    UInt32 instanceCount{ 0u };    ///< Valid draw-slot count in `[0, 64]`.
    UInt32 cellIndex{ 0u };        ///< Global cell index in `CellHeaderBuffer` owning this chunk.
    UInt32 flags{ 0u };            ///< Bit 0: `kSpatialHashChunkFlagDynamic`.
};

/// @brief GPU culling volume for single- or multi-view spatial-hash queries (128 bytes, std430).
/// @details Mirrors `SpatialHashCullingVolume` in `/Engine/RenderCore/culling/SpatialHashLayouts.hlsli`.
///          Volumes sharing the same `viewGroupId` are batched together when walking the block hierarchy.
struct SpatialHashCullingVolumeGpu
{
public:
    Float32 frustumPlanes[6][4]{};   ///< Six inward-pointing unit frustum planes `(nx, ny, nz, d)`.
    Float32
        boundingSphere[4]{};    ///< World-space bounding sphere `(cx, cy, cz, radius)`; `w <= 0` disables sphere test.
    UInt32 viewGroupId{ 0u };   ///< Multi-view batch group identifier (e.g., VSM clipmap or cube-face group).
    UInt32 viewIndex{ 0u };     ///< Output view index associated with this culling volume.
    UInt32 flags{ 0u };         ///< `kSpatialHashVolumeFlagSphereOnly` when only `boundingSphere` is tested.
    UInt32 reserved{ 0u };      ///< Explicit 16-byte alignment padding.
};

static_assert(sizeof(SpatialHashCellBlockGpu) == 32u, "SpatialHashCellBlockGpu must be 32 bytes.");
static_assert(offsetof(SpatialHashCellBlockGpu, level) == 12u);
static_assert(offsetof(SpatialHashCellBlockGpu, coarseCellMaskLow) == 16u);
static_assert(offsetof(SpatialHashCellBlockGpu, coarseCellMaskHigh) == 20u);
static_assert(offsetof(SpatialHashCellBlockGpu, firstCellOffset) == 24u);
static_assert(offsetof(SpatialHashCellBlockGpu, chunkCount) == 28u);
static_assert(std::is_trivially_copyable_v<SpatialHashCellBlockGpu>);

static_assert(sizeof(SpatialHashCellHeaderGpu) == 16u, "SpatialHashCellHeaderGpu must be 16 bytes.");
static_assert(offsetof(SpatialHashCellHeaderGpu, staticChunkCount) == 4u);
static_assert(offsetof(SpatialHashCellHeaderGpu, dynamicChunkCount) == 8u);
static_assert(offsetof(SpatialHashCellHeaderGpu, totalItemCount) == 12u);
static_assert(std::is_trivially_copyable_v<SpatialHashCellHeaderGpu>);

static_assert(sizeof(SpatialHashItemChunkGpu) == 16u, "SpatialHashItemChunkGpu must be 16 bytes.");
static_assert(offsetof(SpatialHashItemChunkGpu, instanceCount) == 4u);
static_assert(offsetof(SpatialHashItemChunkGpu, cellIndex) == 8u);
static_assert(offsetof(SpatialHashItemChunkGpu, flags) == 12u);
static_assert(std::is_trivially_copyable_v<SpatialHashItemChunkGpu>);

static_assert(sizeof(SpatialHashCullingVolumeGpu) == 128u, "SpatialHashCullingVolumeGpu must be 128 bytes.");
static_assert(offsetof(SpatialHashCullingVolumeGpu, boundingSphere) == 96u);
static_assert(offsetof(SpatialHashCullingVolumeGpu, viewGroupId) == 112u);
static_assert(offsetof(SpatialHashCullingVolumeGpu, viewIndex) == 116u);
static_assert(offsetof(SpatialHashCullingVolumeGpu, flags) == 120u);
static_assert(offsetof(SpatialHashCullingVolumeGpu, reserved) == 124u);
static_assert(std::is_trivially_copyable_v<SpatialHashCullingVolumeGpu>);

}   // namespace gp::rendercore
