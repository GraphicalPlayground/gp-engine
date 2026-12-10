// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "virtualgeometry/ClusterCulling.hpp"   // IWYU pragma: keep
#include <type_traits>

namespace gp::renderer
{

/// @brief Compute workgroup size (threads along X) used by `ClusterDagTraverse.hlsl`.
inline constexpr UInt32 kClusterDagTraverseGroupSize = 64u;

/// @brief Default maximum multi-pass indirect BFS depth (4^12 = 16.7M leaves).
inline constexpr UInt32 kClusterDagMaxBfsDepth = 12u;

/// @brief Number of `UInt32` words in a node queue indirect-args buffer (`{ groupCountX, 1, 1, itemCount }`).
inline constexpr UInt32 kClusterDagQueueArgsUintCount = 4u;

/// @brief Number of `UInt32` atomic counters in `ClusterDagTraverseStats` (`kStatCount` in the shader).
inline constexpr UInt32 kClusterDagStatsCounterCount = 11u;

/// @brief Sentinel `clusterSourceGroups[c]` value for LOD 0 leaf clusters (no child group).
inline constexpr UInt32 kClusterDagLeafSourceGroup = 0xFFFFFFFFu;

/// @brief Per-instance seed record fed into `ClusterDagTraverse.hlsl:seedCS` (16 bytes, std430).
struct ClusterDagInstanceRecord
{
public:
    UInt32 instanceIndex{ 0u };   ///< GPU Scene instance slot (`gWorldFromLocal[instanceIndex]`).
    UInt32 rootNodeIndex{ 0u };   ///< Global index of the instance's root `ClusterHierarchyNode`.
    UInt32 materialIndex{ 0u };   ///< Base material table index added to `Meshlet::materialSlot`.
    UInt32 reserved{ 0u };        ///< Reserved padding (0).
};

/// @brief One queued BVH node traversal work item (`gInQueue` / `gOutQueue` / `gPass1OccludedNodes`, 16 bytes).
struct ClusterDagQueueItem
{
public:
    UInt32 instanceIndex{ 0u };   ///< GPU Scene instance slot.
    UInt32 nodeIndex{ 0u };       ///< Global `ClusterHierarchyNode` index.
    UInt32 materialIndex{ 0u };   ///< Base material table index for this instance.
    UInt32 reserved{ 0u };        ///< Reserved padding (0).
};

/// @brief GPU atomic statistics written by `ClusterDagTraverse.hlsl` (44 bytes, 11 `UInt32` counters).
/// @details The page counters come from `PageRequests.hlsli`: `pageRequests - pageDedupHits` pages reached the feedback
///          ring this frame, minus `pageRingOverflows` that did not fit.
struct ClusterDagTraverseStats
{
public:
    UInt32 nodesVisited{ 0u };         ///< Total BVH nodes popped from the BFS queue.
    UInt32 nodesPrunedByError{ 0u };   ///< BVH nodes pruned because `maxParentError` projected `<= threshold`.
    UInt32 nodesFrustumCulled{ 0u };   ///< BVH nodes rejected by the 6 frustum planes.
    UInt32 nodesHzbCulled{ 0u };       ///< BVH nodes rejected by Two-Pass Reverse-Z Hi-Z occlusion.
    UInt32 groupsEvaluated{ 0u };      ///< Leaf `ClusterGroup`s tested against the LOD cut predicate.
    UInt32 clustersSelected{ 0u };     ///< Surviving clusters emitted to `gVisibleClusters`.
    UInt32 clustersCulled{ 0u };       ///< Cut-selected clusters rejected by frustum/cone/subpixel/HZB.
    UInt32 visibleTriangles{ 0u };     ///< Total triangles across all emitted visible clusters.
    UInt32 pageRequests{ 0u };         ///< Page requests issued this frame, resident or not (before deduplication).
    UInt32 pageDedupHits{ 0u };        ///< Requests dropped because the page was already requested this frame.
    UInt32 pageRingOverflows{ 0u };    ///< First-time requests that did not fit in the feedback ring.
};

/// @brief Uniform buffer payload matching `$Globals` of `ClusterDagTraverse.hlsl` (304 bytes).
struct ClusterDagTraverseParams
{
public:
    Float32 viewProj[16]{};          ///< Current unjittered view-projection.
    Float32 hzbViewProj[16]{};       ///< Pass 1: previous unjittered VP; Pass 2: current unjittered VP.
    Float32 frustumPlanes[6][4]{};   ///< 6 normalized inward-pointing Reverse-Z frustum planes.
    Float32 cameraPosition[4]{};     ///< `xyz`: world-space camera position, `w`: unused.
    Float32 viewportSize[4]{};       ///< `xy`: render width/height in pixels, `zw`: HZB mip-0 width/height.
    Float32 lodParams[4]{};          ///< `x`: `projScale`, `y`: `pixelErrorThreshold` (e.g. 1.0), `zw`: unused.
    UInt32 queueLimits[4]{};         ///< `x`: `maxQueueItems`, `y`: `instanceCount`, `zw`: unused.
    UInt32 cullFlags[4]{};   ///< `x`: `ClusterCullFlags`, `y`: `hzbMaxMip`, `z`: `maxVisibleClusters`, `w`: `cullPass`
                             ///< (0/1).
};

static_assert(sizeof(ClusterDagInstanceRecord) == 16u, "ClusterDagInstanceRecord must be 16 bytes.");
static_assert(sizeof(ClusterDagQueueItem) == 16u, "ClusterDagQueueItem must be 16 bytes.");
static_assert(
    sizeof(ClusterDagTraverseStats) == kClusterDagStatsCounterCount * sizeof(UInt32),
    "ClusterDagTraverseStats must hold exactly kClusterDagStatsCounterCount counters."
);
static_assert(sizeof(ClusterDagTraverseParams) == 304u, "ClusterDagTraverseParams must match $Globals (304 bytes).");
static_assert(std::is_trivially_copyable_v<ClusterDagInstanceRecord>);
static_assert(std::is_trivially_copyable_v<ClusterDagQueueItem>);
static_assert(std::is_trivially_copyable_v<ClusterDagTraverseStats>);
static_assert(std::is_trivially_copyable_v<ClusterDagTraverseParams>);

}   // namespace gp::renderer
