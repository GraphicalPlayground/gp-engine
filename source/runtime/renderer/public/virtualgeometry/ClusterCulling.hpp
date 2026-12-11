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

/// @brief `UInt32`s of one pass's SW raster record `{ groupsX, groupsY, groupsZ, clusterCount }`.
/// @details Mirrors `SwRasterArgs.hlsli`. The first three are `dispatchIndirectComputeShader` args; the count lets
///          `MicropolyRaster.hlsl` skip the padding groups of a dispatch wrapped into Y.
inline constexpr UInt32 kSwRasterArgsUintsPerPass = 4u;

/// @brief `UInt32` index of the cluster count inside one pass's SW raster record.
inline constexpr UInt32 kSwRasterArgsClusterCountIndex = 3u;

/// @brief Largest X group count of one SW raster dispatch: the Vulkan minimum for `maxComputeWorkGroupCount[0]`.
inline constexpr UInt32 kSwRasterMaxGroupsX = 65535u;

/// @brief Number of `UInt32` entries in `SwRasterIndirectArgs`: one record for Pass 1 (byte 0) and one for Pass 2
///        (byte 16) (`RND-1101` / `NG-402`).
inline constexpr UInt32 kSwClusterIndirectArgsUintCount = 2u * kSwRasterArgsUintsPerPass;

/// @brief Byte offset of Pass 2 disoccluded SW cluster indirect dispatch args inside `SwRasterIndirectArgs`.
inline constexpr UInt32 kSwClusterPass2IndirectByteOffset =
    kSwRasterArgsUintsPerPass * static_cast<UInt32>(sizeof(UInt32));

/// @brief Empty `SwRasterIndirectArgs`: both passes dispatch `{ 0, 1, 1 }` and hold no cluster.
inline constexpr UInt32 kSwClusterIndirectArgsReset[kSwClusterIndirectArgsUintCount] = {
    0u, 1u, 1u, 0u, 0u, 1u, 1u, 0u
};

/// @brief Wrapped group grid of one SW raster dispatch (one 128-lane group per cluster).
struct SwRasterDispatchGroups
{
    UInt32 x{ 0u };   ///< `min(count, kSwRasterMaxGroupsX)`.
    UInt32 y{ 1u };   ///< `ceil(count / kSwRasterMaxGroupsX)`, at least 1.
};

/// @brief Computes the group grid the GPU appends of `SwRasterArgs.hlsli` leave for `clusterCount` clusters.
/// @param[in] clusterCount Clusters stored in the pass's SW index list.
/// @return `{ min(n, 65535), max(1, ceil(n / 65535)) }`; `X * Y - n` trailing groups are padding.
[[nodiscard]] constexpr SwRasterDispatchGroups getSwRasterDispatchGroups(const UInt32 clusterCount) noexcept
{
    SwRasterDispatchGroups groups{};
    groups.x = clusterCount < kSwRasterMaxGroupsX ? clusterCount : kSwRasterMaxGroupsX;
    groups.y = clusterCount == 0u ? 1u : (clusterCount - 1u) / kSwRasterMaxGroupsX + 1u;
    return groups;
}

/// @brief Linear SW list slot of a wrapped dispatch group (`getSwRasterClusterSlot` in `SwRasterArgs.hlsli`).
/// @param[in] groupX `SV_GroupID.x`.
/// @param[in] groupY `SV_GroupID.y`.
/// @return `groupY * kSwRasterMaxGroupsX + groupX`; the group is padding when it is not below the cluster count.
[[nodiscard]] constexpr UInt32 getSwRasterClusterSlot(const UInt32 groupX, const UInt32 groupY) noexcept
{
    return groupY * kSwRasterMaxGroupsX + groupX;
}

/// @brief Runtime routing bit stored in the high 16 bits of `VisibleCluster::flags` when a cluster is classified for
///        compute software rasterization (`RND-1101`). Low 16 bits hold `rendercore::MeshletFlags`.
inline constexpr UInt32 kVisibleClusterFlagSwRaster = 1u << 16u;

/// @brief Runtime bit stored in `VisibleCluster::flags` when a cluster's geometry and attributes are resident in
///        `GeometryPagePool` and can be decoded directly from the paged byte buffer (`NG-305`).
inline constexpr UInt32 kVisibleClusterFlagPaged = 1u << 17u;

/// @brief Default maximum estimated projected triangle edge length (in pixels) routed to compute software
/// rasterization.
inline constexpr Float32 kSwRasterDefaultMaxTriEdgePx = 4.0f;

/// @brief Default maximum projected cluster bounding-box extent (in pixels) routed to compute software rasterization.
inline constexpr Float32 kSwRasterDefaultMaxClusterBoundsPx = 64.0f;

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
    SplitSwRaster =
        1u << 4u,   ///< Route SW-classified clusters exclusively to `gSwClusterIndices` (omit from HW draw args).
    PageStreaming =
        1u << 5u,   ///< Enforce `GeometryPagePool` residency checks, emit feedback, and fall back to resident parents.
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

/// @brief Classifies whether a cluster should be routed to the compute software rasterizer (`RND-1101`).
/// @details Mirrors `isClusterSwRasterCandidate` in `ClusterCull.hlsl` and `ClusterDagTraverse.hlsl`. Estimates
///          characteristic projected triangle edge length `sqrt(2 * clusterAreaPx / triangleCount)` and checks it
///          against `maxTriEdgePx` (default 4 px) while ensuring the cluster bounding box fits within
///          `maxClusterBoundsPx` (default 64 px) and is not alpha-masked.
/// @param[in] screenExtentX Projected screen-space bounding box width in pixels.
/// @param[in] screenExtentY Projected screen-space bounding box height in pixels.
/// @param[in] triangleCount Cluster triangle count (`1..124`).
/// @param[in] isAlphaMasked True if the cluster uses alpha-tested discard (always routed to HW).
/// @param[in] maxTriEdgePx Maximum estimated triangle edge length in pixels for SW routing.
/// @param[in] maxClusterBoundsPx Maximum cluster bounding-box extent in pixels for SW routing.
/// @return True if the cluster should route to compute SW rasterization, false for HW rasterization.
[[nodiscard]] constexpr bool classifyClusterSwRaster(
    const Float32 screenExtentX,
    const Float32 screenExtentY,
    const UInt32 triangleCount,
    const bool isAlphaMasked,
    const Float32 maxTriEdgePx = kSwRasterDefaultMaxTriEdgePx,
    const Float32 maxClusterBoundsPx = kSwRasterDefaultMaxClusterBoundsPx
) noexcept
{
    if (isAlphaMasked || triangleCount == 0u)
    {
        return false;
    }
    const Float32 maxExtent = (screenExtentX > screenExtentY) ? screenExtentX : screenExtentY;
    if (maxExtent > maxClusterBoundsPx)
    {
        return false;
    }
    const Float32 areaPx =
        ((screenExtentX > 1.0f) ? screenExtentX : 1.0f) * ((screenExtentY > 1.0f) ? screenExtentY : 1.0f);
    // Avoid `std::sqrt` so this helper stays `constexpr`: `2 * areaPx / triCount <= maxTriEdgePx^2`.
    const Float32 avgTriEdgeSq = (2.0f * areaPx) / static_cast<Float32>(triangleCount);
    return avgTriEdgeSq <= (maxTriEdgePx * maxTriEdgePx);
}

static_assert(sizeof(VisibleCluster) == 16u, "VisibleCluster must match ClusterCull.hlsl (16 bytes).");
static_assert(sizeof(OccludedClusterRecord) == 8u, "OccludedClusterRecord must match ClusterCull.hlsl (8 bytes).");
static_assert(sizeof(ClusterCullStats) == 32u, "ClusterCullStats must match ClusterCull.hlsl (32 bytes).");
static_assert(std::is_trivially_copyable_v<VisibleCluster>);
static_assert(std::is_trivially_copyable_v<OccludedClusterRecord>);
static_assert(std::is_trivially_copyable_v<ClusterCullStats>);
static_assert(std::is_trivially_copyable_v<ClusterCullParams>);

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::ClusterCullFlags);
