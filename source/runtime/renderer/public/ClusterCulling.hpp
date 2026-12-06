// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Compute workgroup size (threads along X) used by `ClusterCull.hlsl`.
inline constexpr UInt32 kClusterCullGroupSize = 64u;

/// @brief `ClusterIndirectCounts` slot index holding the total compacted visible cluster count (Pass 1 + Pass 2).
/// @details Layout is two `VkDrawMeshTasksIndirectCommandEXT` triples `{ visibleCount, 1, 1, disoccludedCount, 1, 1 }`
///          so both `multiDrawPrimitiveIndirect` (reads the first `UInt32` at offset 0 or 12) and
///          `dispatchIndirectMeshShader` (reads `{ groupCountX, 1, 1 }` at offset 0 or 12) share one buffer.
inline constexpr UInt32 kClusterCullCountSlotVisible = 0u;

/// @brief `ClusterIndirectCounts` slot index holding the Pass 2 newly disoccluded cluster count (byte offset 12).
inline constexpr UInt32 kClusterCullCountSlotDisoccluded = 3u;

/// @brief Number of `UInt32` entries in `ClusterIndirectCounts` (`2 * 3` for dual `drawIndirectCount` / mesh-task
///        indirect dispatch).
inline constexpr UInt32 kClusterCullCountSlotCount = 6u;

/// @brief Number of `UInt32` atomic counters in `ClusterCullStats`.
inline constexpr UInt32 kClusterCullStatsCounterCount = 8u;

/// @brief Default per-frame capacity for compacted visible clusters and Pass-1-occluded cluster records.
inline constexpr UInt32 kDefaultMaxVisibleClusters = 1u << 18u;

/// @brief Bitmask enabling individual rejection stages inside `ClusterCull.hlsl`.
enum class ClusterCullFlags : UInt32
{
    None = 0u,
    Frustum = 1u << 0u,      ///< Reject clusters outside the 6 inward Reverse-Z frustum planes.
    NormalCone = 1u << 1u,   ///< Reject backfacing clusters via `MeshletBounds` normal cone (skipped if DoubleSided).
    HZB = 1u << 2u,          ///< Reject occluded clusters via Two-Pass Reverse-Z Hi-Z pyramid.
    Subpixel = 1u << 3u,     ///< Reject clusters whose projected screen footprint covers no pixel center.
    All = Frustum | NormalCone | HZB | Subpixel
};

/// @brief Compacted visible cluster record emitted by `ClusterCull.hlsl` (16 bytes, std430).
/// @details Indexed by `DrawIndirectParameters::startInstanceLocation` (`BaseInstance`) in downstream cluster
///          rasterization passes (`RND-805`).
struct VisibleCluster
{
    UInt32 instanceIndex{ 0u };   ///< GPU Scene draw slot (`gWorldFromLocal[instanceIndex]`).
    UInt32 meshletIndex{ 0u };    ///< Global `Meshlet` index inside `GeometryPool`.
    UInt32 materialIndex{ 0u };   ///< Resolved global `GpuMaterial` table index.
    UInt32 flags{ 0u };           ///< `rendercore::MeshletFlags` bits.
};

/// @brief Pass-1 Hi-Z-occluded cluster queued for Pass 2 disocclusion re-testing (8 bytes, std430).
struct OccludedClusterRecord
{
    UInt32 instanceIndex{ 0u };   ///< GPU Scene draw slot.
    UInt32 meshletIndex{ 0u };    ///< Global `Meshlet` index inside `GeometryPool`.
};

/// @brief GPU atomic statistics written by `ClusterCull.hlsl` (32 bytes, 8 `UInt32` counters).
struct ClusterCullStats
{
    UInt32 expandedClusters{ 0u };      ///< Total clusters expanded from visible instances.
    UInt32 frustumCulled{ 0u };         ///< Clusters rejected by the 6 frustum planes.
    UInt32 coneCulled{ 0u };            ///< Clusters rejected by the normal-cone backface test.
    UInt32 hzbCulled{ 0u };             ///< Clusters rejected by Pass 1 or Pass 2 Hi-Z occlusion.
    UInt32 subpixelCulled{ 0u };        ///< Clusters rejected by subpixel pixel-center coverage.
    UInt32 visibleClusters{ 0u };       ///< Surviving compacted clusters emitted to `gVisibleClusters`.
    UInt32 visibleTriangles{ 0u };      ///< Total triangles across all emitted visible clusters.
    UInt32 disoccludedClusters{ 0u };   ///< Clusters recovered in Pass 2 after Pass-1 occlusion.
};

/// @brief Uniform buffer payload matching `$Globals` of `ClusterCull.hlsl`.
struct ClusterCullParams
{
    Float32 viewProj[16]{};          ///< Current unjittered view-projection (subpixel + Pass 2 Hi-Z).
    Float32 hzbViewProj[16]{};       ///< Pass 1: previous unjittered VP; Pass 2: current unjittered VP.
    Float32 frustumPlanes[6][4]{};   ///< 6 normalized inward-pointing Reverse-Z frustum planes.
    Float32 cameraPosition[4]{};     ///< `xyz`: world-space camera position, `w`: unused.
    Float32 viewportSize[4]{};       ///< `xy`: render width/height in pixels, `zw`: HZB mip-0 width/height.
    UInt32 cullFlags[4]{};   ///< `x`: `ClusterCullFlags`, `y`: hzbMaxMip, `z`: maxClusters, `w`: cullPass (0/1).
};

static_assert(sizeof(VisibleCluster) == 16u, "VisibleCluster must match ClusterCull.hlsl (16 bytes).");
static_assert(sizeof(OccludedClusterRecord) == 8u, "OccludedClusterRecord must match ClusterCull.hlsl (8 bytes).");
static_assert(sizeof(ClusterCullStats) == 32u, "ClusterCullStats must match ClusterCull.hlsl (32 bytes).");
static_assert(std::is_trivially_copyable_v<VisibleCluster>);
static_assert(std::is_trivially_copyable_v<OccludedClusterRecord>);
static_assert(std::is_trivially_copyable_v<ClusterCullStats>);
static_assert(std::is_trivially_copyable_v<ClusterCullParams>);

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::ClusterCullFlags);
