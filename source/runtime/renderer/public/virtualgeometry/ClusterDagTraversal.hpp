// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/CullingTypes.hpp"   // IWYU pragma: export
#include "culling/CullingViewParams.hpp"
#include "Renderer.hpp"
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

/// @brief Uniform buffer payload matching `$Globals` of `ClusterDagTraverse.hlsl` (32 bytes).
/// @details Only traversal-wide limits live here: everything per view (matrices, LOD scale, Hi-Z, tests) is read from
///          the `PackedView` list (`ClusterDagViews.hpp`), so one traversal serves every view it is seeded for.
struct ClusterDagTraverseParams
{
public:
    UInt32 queueLimits[4]{};    ///< `x`: `maxQueueItems`, `y`: `instanceCount`, `z`: `ClusterDagDispatchFlags`,
                                ///< `w`: `viewCount`.
    UInt32 outputLimits[4]{};   ///< `x`: visible-list capacity (all views), `y`: draws per view, `z`: `cullPass`
                                ///< (0/1), `w`: Pass-1 occluded-cluster list capacity.
};

/// @brief Packs the `ClusterDagTraverse.hlsl` constants of one traversal (`queueLimits.z` is set per dispatch).
/// @details Every view owns `drawsPerView` hardware draw arguments (`viewIndex * drawsPerView` onwards) and shares the
///          visible-cluster list, whose `visibleCapacity` is the total over all views.
/// @note Pure CPU math: no allocation, no GPU state.
/// @param[in] maxQueueItems Capacity of each node queue.
/// @param[in] dagInstanceCount Instances seeded into the traversal, once per view.
/// @param[in] viewCount Views in the `PackedView` list, in `[1, kClusterDagMaxViews]`.
/// @param[in] visibleCapacity Capacity of the shared visible-cluster list.
/// @param[in] drawsPerView Hardware draw arguments of one view's slice.
/// @param[in] pass Pass 1 or Pass 2.
/// @param[in] maxOccludedClusters Capacity of the Pass-1 occluded-cluster list (0 defaults to `drawsPerView`).
/// @return The constants block.
[[nodiscard]] GP_RENDERER_API ClusterDagTraverseParams makeClusterDagTraverseParams(
    UInt32 maxQueueItems,
    UInt32 dagInstanceCount,
    UInt32 viewCount,
    UInt32 visibleCapacity,
    UInt32 drawsPerView,
    CullPass pass,
    UInt32 maxOccludedClusters = 0u
) noexcept;

static_assert(
    sizeof(ClusterDagTraverseStats) == kClusterDagStatsCounterCount * sizeof(UInt32),
    "ClusterDagTraverseStats must hold exactly kClusterDagStatsCounterCount counters."
);
static_assert(sizeof(ClusterDagTraverseParams) == 32u, "ClusterDagTraverseParams must match $Globals (32 bytes).");
static_assert(std::is_trivially_copyable_v<ClusterDagTraverseStats>);
static_assert(std::is_trivially_copyable_v<ClusterDagTraverseParams>);

}   // namespace gp::renderer
