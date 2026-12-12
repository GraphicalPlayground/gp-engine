// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Runtime bit of `VisibleCluster::flags`: the cluster is routed to the compute software rasterizer.
/// @details The low 16 bits of `flags` hold the cooked `MeshletFlags`; culling writes the runtime bits above them
///          (`GP_VISIBLE_CLUSTER_FLAG_SW_RASTER` in `ClusterCommon.hlsli`).
inline constexpr UInt32 kVisibleClusterFlagSwRaster = 1u << 16u;

/// @brief Runtime bit of `VisibleCluster::flags`: geometry is decoded from the streaming page pool, not the resident
///        geometry pool (`GP_VISIBLE_CLUSTER_FLAG_PAGED`).
inline constexpr UInt32 kVisibleClusterFlagPaged = 1u << 17u;

/// @brief Bit position of the 4-bit DAG LOD level in `VisibleCluster::flags` (`GP_VISIBLE_CLUSTER_LOD_SHIFT`).
inline constexpr UInt32 kVisibleClusterLodShift = 20u;

/// @brief Mask of the DAG LOD level after shifting by `kVisibleClusterLodShift` (`GP_VISIBLE_CLUSTER_LOD_MASK`).
inline constexpr UInt32 kVisibleClusterLodMask = 0xFu;

/// @brief One cluster that survived culling this frame (16 bytes, std430).
/// @details Culling and DAG traversal append these to `gVisibleClusters`; every downstream cluster pass (hardware and
///          software raster, visibility-buffer resolve, shading, debug views) reads them. Cluster draws carry the
///          record index in `DrawIndirectParameters::startInstanceLocation`. Mirrors `VisibleCluster` in
///          `/Engine/RenderCore/geometry/ClusterCommon.hlsli`.
struct VisibleCluster
{
public:
    UInt32 instanceIndex{ 0u };   ///< GPU Scene draw slot (`gWorldFromLocal[instanceIndex]`).
    UInt32 meshletIndex{ 0u };    ///< Global `Meshlet` index inside the geometry pool.
    UInt32 materialIndex{ 0u };   ///< Resolved global material table index.
    UInt32 flags{ 0u };           ///< `MeshletFlags` in the low 16 bits, `kVisibleClusterFlag*` and LOD above.
};

static_assert(sizeof(VisibleCluster) == 16u, "VisibleCluster must match ClusterCommon.hlsli (16 bytes).");
static_assert(offsetof(VisibleCluster, flags) == 12u);
static_assert(std::is_trivially_copyable_v<VisibleCluster>);

}   // namespace gp::rendercore
