// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                // IWYU pragma: keep
#include "geometry/ClusterDag.hpp"
#include "geometry/Meshlet.hpp"
#include "maths/vector/Vector3.hpp"
#include "virtualgeometry/ClusterCulling.hpp"

namespace gp::renderer::tests
{

/// @brief Procedural 4-level crack-free closed-manifold cube-sphere cluster DAG (3,072 leaf triangles -> 12 root
///        triangles), shared by the GPU traversal suites.
/// @details Cluster order: 96 LOD-0 leaves (groups 0..23, 4 each), 24 LOD-1 clusters (groups 24..29, one cube face
///          each), 6 LOD-2 clusters (group 30), 1 root cluster (group 31). `nodes[0]` is the BVH root.
struct ProceduralCubeSphereDag
{
public:
    gp::Vector<gp::math::Vector3<gp::Float32>> positions{};
    gp::Vector<rendercore::ClusterHierarchyNode> nodes{};
    gp::Vector<rendercore::ClusterGroup> groups{};
    gp::Vector<rendercore::Meshlet> clusters{};
    gp::Vector<rendercore::MeshletBounds> clusterBounds{};
    gp::Vector<gp::UInt32> clusterSourceGroups{};
    gp::Vector<gp::UInt32> clusterVertices{};
    gp::Vector<gp::UInt8> clusterTriangles{};
};

/// @brief Builds a watertight 4-level border-locked cube-sphere cluster DAG (96 -> 24 -> 6 -> 1 clusters).
/// @return The DAG, its 4-wide BVH and the cluster geometry.
[[nodiscard]] ProceduralCubeSphereDag buildCubeSphereDag();

/// @brief Deepens the BVH by stacking single-child wrapper nodes above the current root.
/// @details Each wrapper copies the root's bounds and errors, so it never changes the cut; it only adds one BFS level.
///          The cooked root stays `nodes[0]`, and the groups are untouched.
/// @param[in,out] dag DAG whose `nodes` receive the wrappers.
/// @param[in] extraLevels Number of wrapper levels to add.
/// @return Index of the new root (0 when `extraLevels` is 0).
gp::UInt32 deepenCubeSphereDagBvh(ProceduralCubeSphereDag& dag, gp::UInt32 extraLevels);

/// @brief Keeps the clusters of one draw slot.
/// @param[in] visibleClusters GPU-emitted clusters.
/// @param[in] instanceIndex Draw slot to keep.
/// @return The clusters whose `instanceIndex` matches.
[[nodiscard]] gp::Vector<rendercore::VisibleCluster>
    filterVisibleClusters(const gp::Vector<rendercore::VisibleCluster>& visibleClusters, gp::UInt32 instanceIndex);

/// @brief Counts undirected edges whose incidence is not 2 across the emitted clusters.
/// @details Zero means a closed surface: no hole (incidence 1) and no overlapping parent + child (incidence > 2).
/// @param[in] dag DAG the clusters index into.
/// @param[in] visibleClusters GPU-emitted clusters.
/// @return Number of open or over-shared edges (1 if nothing was emitted).
[[nodiscard]] gp::UInt32 countBoundaryCracks(
    const ProceduralCubeSphereDag& dag, const gp::Vector<rendercore::VisibleCluster>& visibleClusters
);

/// @brief Builds a Reverse-Z right-handed look-at view-projection (60 degree FOV, 1:1) and its 6 inward planes.
/// @param[in] eye Camera position.
/// @param[in] target Look-at point.
/// @param[out] outVP View-projection, laid out for the shader's column-major `mul(M, v)`.
/// @param[out] outPlanes Normalized inward frustum planes `(nx, ny, nz, d)`.
void buildReverseZCamera(
    const gp::math::Vector3<gp::Float32>& eye,
    const gp::math::Vector3<gp::Float32>& target,
    gp::Float32 (&outVP)[16],
    gp::Float32 (&outPlanes)[6][4]
) noexcept;

}   // namespace gp::renderer::tests
