// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/MeshUploadValidation.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Returns true if `first + count <= limit`, without overflow.
/// @param[in] first First element of the range.
/// @param[in] count Element count of the range.
/// @param[in] limit Exclusive upper bound.
/// @return True if the range ends at or before `limit`.
[[nodiscard]] constexpr bool isRangeInside(const UInt64 first, const UInt64 count, const UInt64 limit) noexcept
{
    return first + count <= limit;
}

/// @brief Checks the Cluster DAG header against the DAG array sizes (no element values are read).
/// @param[in] desc Mesh whose DAG fields to check.
/// @return True if the mesh has no DAG field at all, or a complete, consistently sized DAG.
[[nodiscard]] bool isValidClusterDagLayout(const MeshUploadDesc& desc) noexcept
{
    const rendercore::ClusterDagHeader& dag = desc.dagHeader;
    const bool hasAnyDagField = dag.nodeCount > 0u || dag.groupCount > 0u || dag.clusterCount > 0u ||
                                !desc.dagNodes.isEmpty() || !desc.dagGroups.isEmpty() || !desc.dagClusters.isEmpty() ||
                                !desc.dagClusterBounds.isEmpty() || !desc.dagClusterSourceGroups.isEmpty() ||
                                !desc.dagClusterVertices.isEmpty() || !desc.dagClusterTriangles.isEmpty();
    if (!hasAnyDagField)
    {
        return true;
    }
    return dag.nodeCount > 0u && dag.groupCount > 0u && dag.clusterCount > 0u && dag.rootNodeIndex < dag.nodeCount &&
           dag.rootGroupIndex < dag.groupCount && desc.dagNodes.size() == dag.nodeCount &&
           desc.dagGroups.size() == dag.groupCount && desc.dagClusters.size() == dag.clusterCount &&
           desc.dagClusterBounds.size() == dag.clusterCount && desc.dagClusterSourceGroups.size() == dag.clusterCount &&
           (desc.dagClusterPageFixups.isEmpty() || desc.dagClusterPageFixups.size() == dag.clusterCount);
}

/// @brief Checks one meshlet (discrete or DAG cluster) against its remap and triangle buffers.
/// @param[in] meshlet Meshlet to check.
/// @param[in] remap Vertex remap buffer the meshlet indexes.
/// @param[in] triangles Local triangle byte buffer the meshlet indexes.
/// @param[in] lodVertexCount Vertex count of the LOD the remap entries are relative to.
/// @return `None`, or the first meshlet error found.
[[nodiscard]] MeshUploadError validateMeshlet(
    const rendercore::Meshlet& meshlet,
    const gp::ConstVectorView<UInt32> remap,
    const gp::ConstVectorView<UInt8> triangles,
    const UInt32 lodVertexCount
) noexcept
{
    const UInt64 triangleIndexCount = static_cast<UInt64>(meshlet.triangleCount) * 3u;
    if (meshlet.vertexCount > rendercore::kMaxMeshletVertices ||
        meshlet.triangleCount > rendercore::kMaxMeshletTriangles ||
        !isRangeInside(meshlet.vertexOffset, meshlet.vertexCount, remap.size()) ||
        !isRangeInside(meshlet.triangleOffset, triangleIndexCount, triangles.size()))
    {
        return MeshUploadError::MeshletOutOfRange;
    }
    for (UInt32 v = 0u; v < meshlet.vertexCount; ++v)
    {
        if (remap[meshlet.vertexOffset + v] >= lodVertexCount)
        {
            return MeshUploadError::MeshletVertexOutOfRange;
        }
    }
    for (UInt64 i = 0u; i < triangleIndexCount; ++i)
    {
        if (triangles[static_cast<gp::USize>(meshlet.triangleOffset + i)] >= meshlet.vertexCount)
        {
            return MeshUploadError::MeshletTriangleOutOfRange;
        }
    }
    return MeshUploadError::None;
}

/// @brief Checks that every index of `lod` is below the LOD's vertex count.
/// @param[in] desc Mesh with a valid layout.
/// @param[in] lod LOD whose index range to scan.
/// @return True if every index is in range.
[[nodiscard]] bool areLodIndicesInRange(const MeshUploadDesc& desc, const rendercore::MeshLod& lod) noexcept
{
    // The layout check sized `indices` from the header, and the cooker writes each chunk 4-byte aligned.
    if (desc.layout.indexFormat == rendercore::IndexFormat::UInt16)
    {
        const UInt16* const indices = reinterpret_cast<const UInt16*>(desc.indices.data()) + lod.firstIndex;
        for (UInt32 i = 0u; i < lod.indexCount; ++i)
        {
            if (indices[i] >= lod.vertexCount)
            {
                return false;
            }
        }
        return true;
    }
    const UInt32* const indices = reinterpret_cast<const UInt32*>(desc.indices.data()) + lod.firstIndex;
    for (UInt32 i = 0u; i < lod.indexCount; ++i)
    {
        if (indices[i] >= lod.vertexCount)
        {
            return false;
        }
    }
    return true;
}

/// @brief Scans the Cluster DAG's element values (child, cluster, and source-group ranges, and every DAG cluster).
/// @param[in] desc Mesh with a valid layout and a DAG.
/// @return `None`, or the first error found.
[[nodiscard]] MeshUploadError validateClusterDagContents(const MeshUploadDesc& desc) noexcept
{
    const rendercore::ClusterDagHeader& dag = desc.dagHeader;
    for (const rendercore::ClusterHierarchyNode& node: desc.dagNodes)
    {
        const bool isLeaf =
            (node.flags & rendercore::ClusterHierarchyNodeFlags::Leaf) != rendercore::ClusterHierarchyNodeFlags::None;
        if (!isRangeInside(node.childOffset, node.childCount, isLeaf ? dag.groupCount : dag.nodeCount))
        {
            return MeshUploadError::InvalidClusterDag;
        }
    }
    for (const rendercore::ClusterGroup& group: desc.dagGroups)
    {
        if (!isRangeInside(group.firstCluster, group.clusterCount, dag.clusterCount))
        {
            return MeshUploadError::InvalidClusterDag;
        }
    }
    for (const UInt32 sourceGroup: desc.dagClusterSourceGroups)
    {
        if (sourceGroup != kClusterDagLeafSourceGroup && sourceGroup >= dag.groupCount)
        {
            return MeshUploadError::InvalidClusterDag;
        }
    }
    for (const rendercore::ClusterPageFixupEntry& fixup: desc.dagClusterPageFixups)
    {
        if (fixup.groupIndex >= dag.groupCount)
        {
            return MeshUploadError::InvalidClusterDag;
        }
    }

    // The DAG is built from LOD 0's vertices: its remap entries are relative to LOD 0.
    const UInt32 lod0VertexCount = desc.lods[0u].vertexCount;
    for (const rendercore::Meshlet& cluster: desc.dagClusters)
    {
        const MeshUploadError error =
            validateMeshlet(cluster, desc.dagClusterVertices, desc.dagClusterTriangles, lod0VertexCount);
        if (error != MeshUploadError::None)
        {
            return error;
        }
    }
    return MeshUploadError::None;
}

}   // namespace

gp::StringView toString(const MeshUploadError error) noexcept
{
    switch (error)
    {
    case MeshUploadError::None:
        return "None";
    case MeshUploadError::InvalidLayout:
        return "InvalidLayout";
    case MeshUploadError::InvalidClusterDag:
        return "InvalidClusterDag";
    case MeshUploadError::IndexOutOfRange:
        return "IndexOutOfRange";
    case MeshUploadError::MeshletOutOfRange:
        return "MeshletOutOfRange";
    case MeshUploadError::MeshletVertexOutOfRange:
        return "MeshletVertexOutOfRange";
    case MeshUploadError::MeshletTriangleOutOfRange:
        return "MeshletTriangleOutOfRange";
    default:
        break;
    }
    return "Unknown";
}

MeshUploadError validateMeshUploadLayout(const MeshUploadDesc& desc) noexcept
{
    const rendercore::MeshLayoutHeader& layout = desc.layout;
    if (layout.vertexCount == 0u || layout.lodCount == 0u ||
        (layout.streams & rendercore::VertexStreamMask::Position) == rendercore::VertexStreamMask::None ||
        (layout.indexFormat != rendercore::IndexFormat::UInt16 &&
         layout.indexFormat != rendercore::IndexFormat::UInt32))
    {
        return MeshUploadError::InvalidLayout;
    }

    for (UInt32 s = 0u; s < rendercore::kVertexStreamCount; ++s)
    {
        const rendercore::VertexStream stream = static_cast<rendercore::VertexStream>(s);
        const bool isPresent =
            (layout.streams & rendercore::toVertexStreamMask(stream)) != rendercore::VertexStreamMask::None;
        const UInt64 expected =
            isPresent ? static_cast<UInt64>(layout.vertexCount) * rendercore::getVertexStreamStride(stream) : 0u;
        if (desc.vertexStreams[s].size() != expected)
        {
            return MeshUploadError::InvalidLayout;
        }
    }

    if (desc.indices.size() !=
            static_cast<UInt64>(layout.indexCount) * rendercore::getIndexStride(layout.indexFormat) ||
        desc.lods.size() != layout.lodCount || desc.sections.size() != layout.sectionCount ||
        desc.meshlets.size() != layout.meshletCount || desc.meshletBounds.size() != layout.meshletCount ||
        desc.meshletVertices.size() != layout.meshletVertexCount ||
        desc.meshletTriangles.size() != layout.meshletTriangleByteCount)
    {
        return MeshUploadError::InvalidLayout;
    }

    for (const rendercore::MeshLod& lod: desc.lods)
    {
        if (!isRangeInside(lod.firstVertex, lod.vertexCount, layout.vertexCount) ||
            !isRangeInside(lod.firstIndex, lod.indexCount, layout.indexCount) ||
            !isRangeInside(lod.firstMeshlet, lod.meshletCount, layout.meshletCount) ||
            !isRangeInside(lod.firstSection, lod.sectionCount, layout.sectionCount))
        {
            return MeshUploadError::InvalidLayout;
        }
    }
    for (const rendercore::MeshSection& section: desc.sections)
    {
        if (!isRangeInside(section.firstIndex, section.indexCount, layout.indexCount) ||
            !isRangeInside(section.firstMeshlet, section.meshletCount, layout.meshletCount))
        {
            return MeshUploadError::InvalidLayout;
        }
    }

    return isValidClusterDagLayout(desc) ? MeshUploadError::None : MeshUploadError::InvalidClusterDag;
}

MeshUploadError validateMeshUploadContents(const MeshUploadDesc& desc) noexcept
{
    for (const rendercore::MeshLod& lod: desc.lods)
    {
        if (!areLodIndicesInRange(desc, lod))
        {
            return MeshUploadError::IndexOutOfRange;
        }
        for (UInt32 m = 0u; m < lod.meshletCount; ++m)
        {
            const MeshUploadError error = validateMeshlet(
                desc.meshlets[lod.firstMeshlet + m], desc.meshletVertices, desc.meshletTriangles, lod.vertexCount
            );
            if (error != MeshUploadError::None)
            {
                return error;
            }
        }
    }
    return (desc.dagHeader.nodeCount > 0u) ? validateClusterDagContents(desc) : MeshUploadError::None;
}

MeshUploadError validateMeshUpload(const MeshUploadDesc& desc) noexcept
{
    const MeshUploadError layoutError = validateMeshUploadLayout(desc);
    return (layoutError != MeshUploadError::None) ? layoutError : validateMeshUploadContents(desc);
}

}   // namespace gp::renderer
