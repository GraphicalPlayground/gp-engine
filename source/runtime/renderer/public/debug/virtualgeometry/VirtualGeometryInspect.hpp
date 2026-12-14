// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Number of hierarchy / LOD depth histogram buckets written by `VirtualGeometryInspect.hlsl`.
inline constexpr UInt32 kVirtualGeometryMaxLodBuckets = 16u;

/// @brief Compute thread-group edge (in pixels) used by `VirtualGeometryInspect.hlsl:mainCS`.
inline constexpr UInt32 kVirtualGeometryInspectTileSize = 8u;

/// @brief Sentinel for unpaged / invalid group, page, or physical slot fields in `VirtualGeometryPickResult`.
inline constexpr UInt32 kVirtualGeometryInvalidId = 0xFFFFFFFFu;

/// @brief `$Globals` uniform block for `VirtualGeometryInspect.hlsl:mainCS` (32 bytes).
struct VirtualGeometryInspectParams
{
public:
    UInt32 dimensions[4]{};   ///< `x`: width, `y`: height, `z`: pickX, `w`: pickY.
    UInt32 flags[4]{};        ///< `x`: enableShaderPrint (0/1), `y`: hasPageFixups (0/1), `zw`: unused.
};

/// @brief Per-pixel inspection payload resolved on the GPU for `(pixelX, pixelY)` (64 bytes, 16 `UInt32` words).
/// @details Matches the first 16 words of `gOutInspect` in `VirtualGeometryInspect.hlsl`.
struct VirtualGeometryPickResult
{
public:
    UInt32 valid{ 0u };                                 ///< `1` if picked pixel hit geometry; `0` for sky.
    UInt32 pixelX{ 0u };                                ///< Picked X pixel coordinate.
    UInt32 pixelY{ 0u };                                ///< Picked Y pixel coordinate.
    UInt32 visId{ 0u };                                 ///< Raw packed 32-bit Visibility Buffer ID.
    UInt32 clusterSlot{ 0u };                           ///< `VisibleCluster` slot index (`unpackVisBufferClusterSlot`).
    UInt32 triangleId{ 0u };                            ///< Cluster-local triangle index (`unpackVisBufferTriangleId`).
    UInt32 instanceIndex{ 0u };                         ///< GPU Scene draw/instance index.
    UInt32 meshletIndex{ 0u };                          ///< Meshlet / cluster fixup index.
    UInt32 groupIndex{ kVirtualGeometryInvalidId };     ///< DAG `ClusterGroup` index (or `kVirtualGeometryInvalidId`).
    UInt32 pageIndex{ kVirtualGeometryInvalidId };      ///< Virtual page index (or `kVirtualGeometryInvalidId`).
    UInt32 physicalSlot{ kVirtualGeometryInvalidId };   ///< Physical page-pool slot (or `kVirtualGeometryInvalidId`).
    UInt32 pageFlags{ 0u };                             ///< `PageResidencyFlags` bitmask of `pageIndex`.
    UInt32 materialIndex{ 0u };                         ///< Global material / shading-bin ID.
    UInt32 rasterBin{ 0u };                             ///< `RasterBinKind` (`0` = FixedFunction, `1` = Masked).
    UInt32 lodLevel{ 0u };                              ///< Active cluster hierarchy / LOD depth.
    UInt32 isSwRaster{ 0u };                            ///< `1` if rasterized by compute SW rasterizer; `0` if HW.
};

/// @brief Complete GPU readback payload of `VirtualGeometryInspect.hlsl` (128 bytes): pixel pick + LOD histogram.
struct VirtualGeometryInspectData
{
public:
    VirtualGeometryPickResult pick{};                       ///< Picked pixel cluster/group/page/instance.
    UInt32 lodHistogram[kVirtualGeometryMaxLodBuckets]{};   ///< Covered pixels per hierarchy/LOD depth.
};

/// @brief Total `UInt32` words in `VirtualGeometryInspectData` (`16 + 16 = 32`).
inline constexpr UInt32 kVirtualGeometryInspectUintCount =
    static_cast<UInt32>(sizeof(VirtualGeometryInspectData) / sizeof(UInt32));

static_assert(sizeof(VirtualGeometryInspectParams) == 32u);
static_assert(sizeof(VirtualGeometryPickResult) == 64u);
static_assert(sizeof(VirtualGeometryInspectData) == 128u);
static_assert(kVirtualGeometryInspectUintCount == 32u);
static_assert(std::is_trivially_copyable_v<VirtualGeometryInspectParams>);
static_assert(std::is_trivially_copyable_v<VirtualGeometryPickResult>);
static_assert(std::is_trivially_copyable_v<VirtualGeometryInspectData>);

}   // namespace gp::renderer
