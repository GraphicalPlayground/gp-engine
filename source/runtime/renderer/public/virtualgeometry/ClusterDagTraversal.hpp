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

/// @brief Deepest BVH the traversal walks (4^12 = 16.7M leaves); deeper frontiers fall back to the root group.
inline constexpr UInt32 kClusterDagMaxBfsDepth = 12u;

/// @brief Number of `UInt32` words in a node queue indirect-args record (`ClusterDagQueue.hlsli`):
///        `{ groupCountX, groupCountY, groupCountZ, writeTotal }`.
inline constexpr UInt32 kClusterDagQueueArgsUintCount = 4u;

/// @brief Number of `UInt32` atomic counters in `ClusterDagTraverseStats` (`kStatCount` in the shader).
inline constexpr UInt32 kClusterDagStatsCounterCount = 14u;

/// @brief Sentinel `clusterSourceGroups[c]` value for LOD 0 leaf clusters (no child group).
inline constexpr UInt32 kClusterDagLeafSourceGroup = 0xFFFFFFFFu;

/// @brief Per-instance record the traversal reads for every node of that instance (16 bytes, std430).
struct ClusterDagInstanceRecord
{
public:
    UInt32 instanceIndex{ 0u };   ///< GPU Scene instance slot (`gWorldFromLocal[instanceIndex]`).
    UInt32 rootNodeIndex{ 0u };   ///< Global index of the instance's root `ClusterHierarchyNode`.
    UInt32 materialIndex{ 0u };   ///< Base material table index added to `Meshlet::materialSlot`.
    UInt32 reserved{ 0u };        ///< Low 16 bits: mesh section count (draw slots `instanceIndex + section`).
};

/// @brief One queued BVH node (`gInQueue` / `gOutQueue` / `gPass1OccludedNodes`, 8 bytes).
/// @details Everything per-instance (transform slot, material, sections) is read once from `gDagInstances`, so the
///          queues carry only the two indices that differ per node.
struct ClusterDagQueueItem
{
public:
    UInt32 dagInstanceIndex{ 0u };   ///< Index into the `ClusterDagInstanceRecord` list.
    UInt32 nodeIndex{ 0u };          ///< Global `ClusterHierarchyNode` index.
};

/// @brief GPU atomic statistics written by `ClusterDagTraverse.hlsl` (56 bytes, 14 `UInt32` counters).
/// @details The page counters come from `PageRequests.hlsli`: `pageRequests - pageDedupHits` pages reached the feedback
///          ring this frame, minus `pageRingOverflows` that did not fit. The last three measure the bounded buffers:
///          `nodeQueueWriteTotal > nodeQueueStored` means some subtrees drew their instance's root group instead of
///          their own cut, and a non-zero `visibleClustersDropped` means the visible list was too small.
struct ClusterDagTraverseStats
{
public:
    UInt32 nodesVisited{ 0u };             ///< Total BVH nodes popped from the BFS queue.
    UInt32 nodesPrunedByError{ 0u };       ///< BVH nodes pruned because `maxParentError` projected `<= threshold`.
    UInt32 nodesFrustumCulled{ 0u };       ///< BVH nodes rejected by the 6 frustum planes.
    UInt32 nodesHzbCulled{ 0u };           ///< BVH nodes rejected by Two-Pass Reverse-Z Hi-Z occlusion.
    UInt32 groupsEvaluated{ 0u };          ///< Leaf `ClusterGroup`s tested against the LOD cut predicate.
    UInt32 clustersSelected{ 0u };         ///< Surviving clusters emitted to `gVisibleClusters`.
    UInt32 clustersCulled{ 0u };           ///< Cut-selected clusters rejected by frustum/cone/subpixel/HZB.
    UInt32 visibleTriangles{ 0u };         ///< Total triangles across all emitted visible clusters.
    UInt32 pageRequests{ 0u };             ///< Page requests issued this frame, resident or not (before deduplication).
    UInt32 pageDedupHits{ 0u };            ///< Requests dropped because the page was already requested this frame.
    UInt32 pageRingOverflows{ 0u };        ///< First-time requests that did not fit in the feedback ring.
    UInt32 nodeQueueWriteTotal{ 0u };      ///< Node queue appends attempted (next-level and pass-1 occluded lists).
    UInt32 nodeQueueStored{ 0u };          ///< Node queue appends that fit in the queue capacity.
    UInt32 visibleClustersDropped{ 0u };   ///< Selected clusters that did not fit in `gVisibleClusters`.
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
    UInt32 queueLimits[4]{};   ///< `x`: `maxQueueItems`, `y`: `instanceCount`, `z`: `ClusterDagDispatchFlags`, `w`: 0.
    UInt32 cullFlags[4]{};   ///< `x`: `ClusterCullFlags`, `y`: `hzbMaxMip`, `z`: `maxVisibleClusters`, `w`: `cullPass`
                             ///< (0/1).
};

static_assert(sizeof(ClusterDagInstanceRecord) == 16u, "ClusterDagInstanceRecord must be 16 bytes.");
static_assert(sizeof(ClusterDagQueueItem) == 8u, "ClusterDagQueueItem must match ClusterDagQueue.hlsli (8 bytes).");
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
