// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerMesh.hpp"
#include "CoreMinimal.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"

namespace gp::cooker
{

/// @brief Default target number of clusters per partitioned group (matches Phase 10 DAG fan-in of 4-8).
inline constexpr UInt32 kDefaultClusterPartitionTargetSize = 4u;

/// @brief Configuration for partitioning clusters into spatially and topologically coherent groups.
struct ClusterPartitionSettings
{
public:
    UInt32 targetGroupSize{ kDefaultClusterPartitionTargetSize };   ///< Desired cluster count per group (>= 1).
    bool useSpatialBounds{ true };       ///< Supply vertex positions for spatial proximity fallback across seams.
    bool respectMaterialSlots{ true };   ///< Prevent merging clusters with different `Meshlet::materialSlot`.
};

/// @brief Contiguous range of cluster indices belonging to one partitioned group.
struct ClusterPartitionGroup
{
public:
    UInt32 firstCluster{ 0u };   ///< Offset into `ClusterPartitionResult::groupedClusterIndices`.
    UInt32 clusterCount{ 0u };   ///< Number of clusters assigned to this group.
    UInt32 materialSlot{ 0u };   ///< Shared `Meshlet::materialSlot` when `respectMaterialSlots` is enabled.
};

/// @brief Output of `partitionClusters`: per-cluster group IDs and compacted group ranges.
struct ClusterPartitionResult
{
public:
    gp::Vector<UInt32> clusterGroupIds{};         ///< Parallel to input `meshlets`: group ID in `[0, groups.size())`.
    gp::Vector<UInt32> groupedClusterIndices{};   ///< Input cluster indices compacted by group (`groups[g]`).
    gp::Vector<ClusterPartitionGroup> groups{};   ///< Contiguous group descriptors.
    UInt32 minGroupSize{ 0u };                    ///< Smallest non-empty group size (0 when empty).
    UInt32 maxGroupSize{ 0u };                    ///< Largest group size (0 when empty).
};

/// @brief Inter-cluster boundary edge metrics for evaluating partition cut quality.
struct ClusterPartitionBoundaryStats
{
public:
    UInt32 totalInterClusterEdges{ 0u };    ///< Undirected edges shared by two or more distinct clusters.
    UInt32 crossGroupBoundaryEdges{ 0u };   ///< Inter-cluster edges whose incident clusters belong to different groups.
    UInt32 intraGroupSharedEdges{
        0u
    };   ///< Inter-cluster edges absorbed inside one group (unlocked for DAG simplify).
    Float32 boundaryCutRatio{ 0.0f };   ///< `crossGroupBoundaryEdges / totalInterClusterEdges` (0 if no shared edges).
};

/// @brief Partitions neighboring meshlet clusters into balanced groups minimizing shared boundary edges.
/// @details Wraps vendored `meshopt_partitionClusters` (agglomerative graph clustering weighted by shared vertex
///          count and optional spatial bounding-sphere proximity). When `settings.respectMaterialSlots` is enabled,
///          clusters are bucketed by `Meshlet::materialSlot` before partitioning so material boundaries are never
///          crossed.
/// @param[in] meshlets Input cluster descriptors (each must have `vertexCount > 0` and valid `vertexOffset`).
/// @param[in] meshletVertices Flat `UInt32` vertex remap buffer referenced by `meshlets`.
/// @param[in] positions Optional vertex positions for spatial proximity fallback; may be empty when
///                      `settings.useSpatialBounds` is false.
/// @param[in] settings Partitioning parameters (`targetGroupSize` must be >= 1).
/// @param[out] outResult Receives per-cluster group IDs, compacted group index ranges, and size bounds.
/// @return True on success (including empty `meshlets`), or false if inputs are malformed.
[[nodiscard]] GP_COOKER_MESH_API bool partitionClusters(
    gp::ConstVectorView<rendercore::Meshlet> meshlets,
    gp::ConstVectorView<UInt32> meshletVertices,
    gp::ConstVectorView<rendercore::VertexPosition> positions,
    const ClusterPartitionSettings& settings,
    ClusterPartitionResult& outResult
) noexcept;

/// @brief Computes inter-cluster boundary edge counts for a cluster-to-group assignment.
/// @details Scans all triangles across `meshlets`, resolves meshlet-local indices through `meshletVertices`, and
///          classifies every undirected inter-cluster edge as either intra-group (all incident clusters share a
///          group ID) or cross-group (incident clusters span multiple groups).
/// @param[in] meshlets Input cluster descriptors.
/// @param[in] meshletVertices Flat `UInt32` vertex remap buffer referenced by `meshlets`.
/// @param[in] meshletTriangles Flat `UInt8` local triangle index buffer referenced by `meshlets`.
/// @param[in] clusterGroupIds Group ID per cluster (must have `clusterGroupIds.size() == meshlets.size()`).
/// @return Boundary edge statistics (zeroed if inputs are empty or mismatched).
[[nodiscard]] GP_COOKER_MESH_API ClusterPartitionBoundaryStats computeClusterPartitionBoundaryStats(
    gp::ConstVectorView<rendercore::Meshlet> meshlets,
    gp::ConstVectorView<UInt32> meshletVertices,
    gp::ConstVectorView<UInt8> meshletTriangles,
    gp::ConstVectorView<UInt32> clusterGroupIds
) noexcept;

}   // namespace gp::cooker
