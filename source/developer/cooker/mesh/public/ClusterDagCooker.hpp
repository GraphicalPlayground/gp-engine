// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetBlobWriter.hpp"
#include "ClusterPartitioner.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerMesh.hpp"
#include "CoreMinimal.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"

namespace gp::thread
{

class JobSystem;

}   // namespace gp::thread

namespace gp::cooker
{

/// @brief Sentinel `ClusterDagData::clusterSourceGroups` value for LOD 0 leaf clusters (no child group).
inline constexpr UInt32 kClusterDagLeafSourceGroup = 0xFFFFFFFFu;

/// @brief Configuration for offline Cluster DAG construction (`CK-1003`).
struct ClusterDagCookSettings
{
public:
    UInt32 targetGroupSize{
        kDefaultClusterPartitionTargetSize
    };   ///< Clusters per partitioned group (4..8 recommended).
    Float32 meshletConeWeight{ 0.25f };   ///< Normal-cone weight passed to `meshopt_buildMeshlets`.
    Float32 simplifyRatio{ 0.5f };        ///< Target triangle retention per DAG level (default 50%).
    Float32 normalWeight{ 0.5f };         ///< Error of a unit normal change, as a fraction of the group's extent.
};

/// @brief Complete offline Cluster DAG ready for serialization into `asset::ChunkType::ClusterDag` or CPU LOD
/// evaluation.
struct ClusterDagData
{
public:
    rendercore::ClusterDagHeader header{};                   ///< Summary counts and root indices.
    gp::Vector<rendercore::ClusterHierarchyNode> nodes{};    ///< Top-down 4-wide BVH nodes (`nodes[0]` is root).
    gp::Vector<rendercore::ClusterGroup> groups{};           ///< Partitioned sibling groups across all DAG levels.
    gp::Vector<rendercore::Meshlet> clusters{};              ///< Flat cluster array across all DAG levels.
    gp::Vector<rendercore::MeshletBounds> clusterBounds{};   ///< Parallel culling bounds per cluster.
    gp::Vector<UInt32> clusterSourceGroups{};                ///< Child `ClusterGroup` index that produced each cluster
                                                             ///< (`kClusterDagLeafSourceGroup` for leaves).
    gp::Vector<UInt32> clusterVertices{};                    ///< Global vertex indices referenced by `clusters`.
    gp::Vector<UInt8> clusterTriangles{};                    ///< 4-byte aligned `UInt8x3` local triangles per cluster.
};

/// @brief Builds a crack-free, strictly monotonic Cluster DAG bottom-up from an indexed triangle mesh.
/// @details Algorithm:
///          1. Build LOD 0 leaf meshlets (`64` vertices / `124` triangles) per material slot.
///          2. Iteratively partition active clusters into groups of 4-8 minimizing shared boundary edges
///             (`partitionClusters`), lock each group's outer border vertices (`meshopt_SimplifyLockBorder`), simplify
///             its interior by `simplifyRatio` (50%), compute conservative monotonic `parentError >= max(childError)`
///             and enclosing `parentBounds`, and re-split into parent clusters.
///          3. Repeat until a single root cluster remains, then build a 4-wide BVH (`ClusterHierarchyNode`) over all
///             `ClusterGroup`s.
/// @param[in] positions Mesh-local vertex positions.
/// @param[in] indices Triangle index list (must be non-empty and a multiple of 3).
/// @param[in] triangleMaterialSlots Optional per-triangle material slot (`indices.size() / 3`), or empty for slot 0.
/// @param[in] settings DAG cooker parameters.
/// @param[out] outDag Receives the constructed Cluster DAG.
/// @param[in] normals Unit vertex normals (one per position), or empty. With normals, the error of a cluster includes
///            how much its shading changed, not only how far its surface moved.
/// @param[in,out] jobSystem Job system simplifying the groups of a level in parallel, or nullptr. The DAG is the same.
/// @return True on success, or false if inputs are malformed.
[[nodiscard]] GP_COOKER_MESH_API bool buildClusterDag(
    gp::ConstVectorView<rendercore::VertexPosition> positions,
    gp::ConstVectorView<UInt32> indices,
    gp::ConstVectorView<UInt32> triangleMaterialSlots,
    const ClusterDagCookSettings& settings,
    ClusterDagData& outDag,
    gp::ConstVectorView<math::Vector3F> normals = {},
    gp::thread::JobSystem* jobSystem = nullptr
) noexcept;

/// @brief Serializes `dag` into the binary payload format stored in `asset::ChunkType::ClusterDag`.
/// @param[in] dag Source Cluster DAG.
/// @param[out] outBytes Receives the serialized little-endian byte stream.
/// @return True on success, or false if `dag` has inconsistent array sizes.
[[nodiscard]] GP_COOKER_MESH_API bool
    serializeClusterDag(const ClusterDagData& dag, gp::Vector<UInt8>& outBytes) noexcept;

/// @brief Deserializes a `ClusterDagData` from a `asset::ChunkType::ClusterDag` payload.
/// @param[in] bytes Raw chunk bytes.
/// @param[out] outDag Receives the validated Cluster DAG.
/// @return True if `bytes` is structurally valid, false otherwise.
[[nodiscard]] GP_COOKER_MESH_API bool
    deserializeClusterDag(gp::ConstVectorView<UInt8> bytes, ClusterDagData& outDag) noexcept;

/// @brief Serializes `dag` and appends it as a `asset::ChunkType::ClusterDag` chunk to `writer`.
/// @param[in] dag Source Cluster DAG.
/// @param[in,out] writer Blob writer receiving the chunk.
/// @return True on success.
[[nodiscard]] GP_COOKER_MESH_API bool writeClusterDagChunk(const ClusterDagData& dag, AssetBlobWriter& writer) noexcept;

/// @brief Evaluates the exact crack-free LOD cut over `dag` for a camera position and screen-space pixel error limit.
/// @details Traverses the BVH (`nodes[0]`) pruning subtrees whose `maxParentError` projects `<= pixelErrorThreshold`,
///          then selects every cluster `c` whose own creation error projects `<= pixelErrorThreshold` while its
///          owning group's `parentError` projects `> pixelErrorThreshold`.
/// @param[in] dag Cluster DAG to evaluate.
/// @param[in] cameraPosition Camera position in mesh-local space.
/// @param[in] projScale Perspective pixel projection scale (`0.5 * viewportHeight * P[1][1]`).
/// @param[in] pixelErrorThreshold Maximum tolerated screen-space error in pixels (e.g. `1.0f`).
/// @param[out] outClusterIndices Receives selected cluster indices into `dag.clusters`.
GP_COOKER_MESH_API void selectClusterDagCut(
    const ClusterDagData& dag,
    const math::Vector3<Float32>& cameraPosition,
    Float32 projScale,
    Float32 pixelErrorThreshold,
    gp::Vector<UInt32>& outClusterIndices
) noexcept;

}   // namespace gp::cooker
