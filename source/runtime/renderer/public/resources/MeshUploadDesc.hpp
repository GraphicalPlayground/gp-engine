// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"

namespace gp::renderer
{

/// @brief Non-owning byte views of one cooked mesh, ready to copy into the `GeometryPool` as-is.
/// @details Every view points at `rendercore` layouts exactly as the cooker wrote them (ADR-0066 R6), so an upload is
///          a straight copy into the pool's buffers. `layout` holds the counts each view's size must match; a stream
///          the mesh does not have (`layout.streams`) has an empty view.
/// @note The views only need to outlive the call they are passed to; the renderer copies what it keeps.
struct MeshUploadDesc
{
    /// @brief Debug label of the mesh.
    gp::StringView debugName{};

    /// @brief Counts, bounds, index format and stream mask of the mesh.
    rendercore::MeshLayoutHeader layout{};

    /// @brief `layout.lodCount` LODs, LOD 0 first.
    gp::ConstVectorView<rendercore::MeshLod> lods{};

    /// @brief `layout.sectionCount` sections.
    gp::ConstVectorView<rendercore::MeshSection> sections{};

    /// @brief `layout.vertexCount * getVertexStreamStride(stream)` bytes per present stream, indexed by `VertexStream`.
    gp::ConstVectorView<UInt8> vertexStreams[rendercore::kVertexStreamCount]{};

    /// @brief `layout.indexCount * getIndexStride(layout.indexFormat)` bytes.
    gp::ConstVectorView<UInt8> indices{};

    /// @brief `layout.meshletCount` meshlets.
    gp::ConstVectorView<rendercore::Meshlet> meshlets{};

    /// @brief `layout.meshletCount` meshlet bounds, parallel to `meshlets`.
    gp::ConstVectorView<rendercore::MeshletBounds> meshletBounds{};

    /// @brief `layout.meshletVertexCount` vertex remap entries.
    gp::ConstVectorView<UInt32> meshletVertices{};

    /// @brief `layout.meshletTriangleByteCount` bytes of local triangles.
    gp::ConstVectorView<UInt8> meshletTriangles{};

    /// @brief Optional Cluster DAG header (`nodeCount == 0` when the mesh has no cooked DAG).
    rendercore::ClusterDagHeader dagHeader{};

    /// @brief `dagHeader.nodeCount` BVH nodes with mesh-local `childOffset` (rebased during upload).
    gp::ConstVectorView<rendercore::ClusterHierarchyNode> dagNodes{};

    /// @brief `dagHeader.groupCount` sibling cluster groups with mesh-local `firstCluster` (rebased during upload).
    gp::ConstVectorView<rendercore::ClusterGroup> dagGroups{};

    /// @brief `dagHeader.clusterCount` DAG clusters with mesh-local vertex/triangle offsets (rebased during upload).
    gp::ConstVectorView<rendercore::Meshlet> dagClusters{};

    /// @brief `dagHeader.clusterCount` DAG cluster culling bounds, parallel to `dagClusters`.
    gp::ConstVectorView<rendercore::MeshletBounds> dagClusterBounds{};

    /// @brief `dagHeader.clusterCount` child group indices (`kClusterDagLeafSourceGroup` for leaves; rebased).
    gp::ConstVectorView<UInt32> dagClusterSourceGroups{};

    /// @brief LOD-0 vertex indices referenced by `dagClusters`.
    gp::ConstVectorView<UInt32> dagClusterVertices{};

    /// @brief 4-byte aligned local triangle bytes referenced by `dagClusters`.
    gp::ConstVectorView<UInt8> dagClusterTriangles{};

    /// @brief Optional per-cluster page fixup entries (`dagHeader.clusterCount` when `ChunkType::ClusterPages` exists).
    gp::ConstVectorView<rendercore::ClusterPageFixupEntry> dagClusterPageFixups{};

    /// @brief Base virtual page ID registered in `GeometryPagePool` for rebasing `dagClusterPageFixups` (`0xFFFFFFFF`
    ///        when unpaged).
    UInt32 dagBaseVirtualPageId{ rendercore::kClusterPageInvalidIndex };
};

}   // namespace gp::renderer
