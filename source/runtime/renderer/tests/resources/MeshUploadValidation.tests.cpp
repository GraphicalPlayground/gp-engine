// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/MeshUploadValidation.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Two-LOD mesh (4 + 3 vertices, one triangle and one meshlet per LOD) with a one-cluster Cluster DAG.
/// @details LOD 1 starts at vertex 4, so its indices and remap entries are LOD-relative values below 3: a check that
///          compared against the whole mesh (7 vertices) instead of the LOD would miss the corruptions below.
///          Every member is mutable so each test corrupts exactly one value.
struct ValidationMesh
{
    UInt8 positions[7u * 12u]{};
    UInt8 tangentFrames[7u * 8u]{};
    UInt8 uv0[7u * 4u]{};
    UInt32 indices[6]{ 0u, 1u, 3u, 0u, 1u, 2u };
    rendercore::MeshLod lods[2]{};
    rendercore::MeshSection sections[2]{};
    rendercore::Meshlet meshlets[2]{};
    rendercore::MeshletBounds meshletBounds[2]{};
    UInt32 meshletVertices[6]{ 0u, 1u, 3u, 0u, 1u, 2u };
    UInt8 meshletTriangles[8]{ 0u, 1u, 2u, 0u, 0u, 1u, 2u, 0u };

    rendercore::ClusterHierarchyNode dagNode{};
    rendercore::ClusterGroup dagGroup{};
    rendercore::Meshlet dagCluster{};
    rendercore::MeshletBounds dagClusterBounds{};
    UInt32 dagSourceGroup{ kClusterDagLeafSourceGroup };
    UInt32 dagClusterVertices[3]{ 0u, 2u, 3u };
    UInt8 dagClusterTriangles[4]{ 0u, 1u, 2u, 0u };
    rendercore::ClusterPageFixupEntry dagFixup{ 0u, 0u, 0u, rendercore::kClusterPageInvalidIndex };

    MeshUploadDesc desc{};

    ValidationMesh() noexcept
    {
        lods[0] = rendercore::MeshLod{ 0u, 4u, 0u, 3u, 0u, 1u, 0u, 1u, 0.0f };
        lods[1] = rendercore::MeshLod{ 4u, 3u, 3u, 3u, 1u, 1u, 1u, 1u, 1.0f };
        sections[0].indexCount = 3u;
        sections[0].meshletCount = 1u;
        sections[1].firstIndex = 3u;
        sections[1].indexCount = 3u;
        sections[1].firstMeshlet = 1u;
        sections[1].meshletCount = 1u;
        meshlets[0] = rendercore::Meshlet{ 0u, 0u, 3u, 1u, rendercore::MeshletFlags::None, 0u };
        meshlets[1] = rendercore::Meshlet{ 3u, 4u, 3u, 1u, rendercore::MeshletFlags::None, 0u };

        dagNode.flags = rendercore::ClusterHierarchyNodeFlags::Leaf;
        dagNode.childCount = 1u;
        dagGroup.clusterCount = 1u;
        dagCluster = rendercore::Meshlet{ 0u, 0u, 3u, 1u, rendercore::MeshletFlags::None, 0u };

        desc.debugName = "ValidationMesh";
        desc.layout.vertexCount = 7u;
        desc.layout.indexCount = 6u;
        desc.layout.lodCount = 2u;
        desc.layout.sectionCount = 2u;
        desc.layout.meshletCount = 2u;
        desc.layout.meshletVertexCount = 6u;
        desc.layout.meshletTriangleByteCount = sizeof(meshletTriangles);
        desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(lods, 2u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(sections, 2u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(positions, sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
        desc.meshlets = gp::ConstVectorView<rendercore::Meshlet>(meshlets, 2u);
        desc.meshletBounds = gp::ConstVectorView<rendercore::MeshletBounds>(meshletBounds, 2u);
        desc.meshletVertices = gp::ConstVectorView<UInt32>(meshletVertices, 6u);
        desc.meshletTriangles = gp::ConstVectorView<UInt8>(meshletTriangles, sizeof(meshletTriangles));

        desc.dagHeader.nodeCount = 1u;
        desc.dagHeader.groupCount = 1u;
        desc.dagHeader.clusterCount = 1u;
        desc.dagNodes = gp::ConstVectorView<rendercore::ClusterHierarchyNode>(&dagNode, 1u);
        desc.dagGroups = gp::ConstVectorView<rendercore::ClusterGroup>(&dagGroup, 1u);
        desc.dagClusters = gp::ConstVectorView<rendercore::Meshlet>(&dagCluster, 1u);
        desc.dagClusterBounds = gp::ConstVectorView<rendercore::MeshletBounds>(&dagClusterBounds, 1u);
        desc.dagClusterSourceGroups = gp::ConstVectorView<UInt32>(&dagSourceGroup, 1u);
        desc.dagClusterVertices = gp::ConstVectorView<UInt32>(dagClusterVertices, 3u);
        desc.dagClusterTriangles = gp::ConstVectorView<UInt8>(dagClusterTriangles, sizeof(dagClusterTriangles));
        desc.dagClusterPageFixups = gp::ConstVectorView<rendercore::ClusterPageFixupEntry>(&dagFixup, 1u);
    }

    ValidationMesh(const ValidationMesh&) = delete;   // `desc` points into this object.
    ValidationMesh& operator=(const ValidationMesh&) = delete;
};

}   // namespace

TEST(MeshUploadValidationTest, ToStringNamesEveryError)
{
    EXPECT_EQ(toString(MeshUploadError::None), gp::StringView("None"));
    EXPECT_EQ(toString(MeshUploadError::InvalidLayout), gp::StringView("InvalidLayout"));
    EXPECT_EQ(toString(MeshUploadError::InvalidClusterDag), gp::StringView("InvalidClusterDag"));
    EXPECT_EQ(toString(MeshUploadError::IndexOutOfRange), gp::StringView("IndexOutOfRange"));
    EXPECT_EQ(toString(MeshUploadError::MeshletOutOfRange), gp::StringView("MeshletOutOfRange"));
    EXPECT_EQ(toString(MeshUploadError::MeshletVertexOutOfRange), gp::StringView("MeshletVertexOutOfRange"));
    EXPECT_EQ(toString(MeshUploadError::MeshletTriangleOutOfRange), gp::StringView("MeshletTriangleOutOfRange"));
    EXPECT_EQ(toString(static_cast<MeshUploadError>(200u)), gp::StringView("Unknown"));
}

TEST(MeshUploadValidationTest, WellFormedMeshPassesEveryCheck)
{
    const ValidationMesh mesh{};
    EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::None);
    EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::None);
    EXPECT_EQ(validateMeshUpload(mesh.desc), MeshUploadError::None);
}

TEST(MeshUploadValidationTest, LayoutRejectsSizesAndRangesThatDisagreeWithTheHeader)
{
    {
        ValidationMesh mesh{};
        mesh.desc.vertexStreams[0] = gp::ConstVectorView<UInt8>(mesh.positions, 12u);
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidLayout);
    }
    {
        ValidationMesh mesh{};
        mesh.desc.layout.meshletCount = 3u;   // Views hold 2.
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidLayout);
    }
    {
        ValidationMesh mesh{};
        mesh.lods[1].firstVertex = 5u;   // [5, 8) is past the 7 vertices.
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidLayout);
    }
    {
        ValidationMesh mesh{};
        mesh.sections[1].firstIndex = 2u;
        mesh.sections[1].indexCount = 0xFFFFFFFFu;   // Would wrap a 32-bit range check.
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidLayout);
    }
    {
        ValidationMesh mesh{};
        mesh.desc.layout.indexFormat = static_cast<rendercore::IndexFormat>(7u);
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidLayout);
    }
}

TEST(MeshUploadValidationTest, LayoutRejectsPartialOrMissizedClusterDags)
{
    {
        ValidationMesh mesh{};
        mesh.desc.dagHeader.rootGroupIndex = 1u;
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        ValidationMesh mesh{};
        mesh.desc.dagHeader.nodeCount = 0u;   // Arrays present, header says none.
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        ValidationMesh mesh{};
        mesh.desc.dagClusterSourceGroups = gp::ConstVectorView<UInt32>{};
        EXPECT_EQ(validateMeshUploadLayout(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        // A mesh with no DAG field at all is valid.
        ValidationMesh mesh{};
        mesh.desc.dagHeader = rendercore::ClusterDagHeader{};
        mesh.desc.dagNodes = {};
        mesh.desc.dagGroups = {};
        mesh.desc.dagClusters = {};
        mesh.desc.dagClusterBounds = {};
        mesh.desc.dagClusterSourceGroups = {};
        mesh.desc.dagClusterVertices = {};
        mesh.desc.dagClusterTriangles = {};
        mesh.desc.dagClusterPageFixups = {};
        EXPECT_EQ(validateMeshUpload(mesh.desc), MeshUploadError::None);
    }
}

TEST(MeshUploadValidationTest, ContentsRejectIndicesPastTheirLodVertexCount)
{
    {
        ValidationMesh mesh{};
        mesh.indices[4] = 3u;   // LOD 1 has 3 vertices (still below the mesh's 7).
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::IndexOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.indices[0] = 4u;   // LOD 0 has 4 vertices.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::IndexOutOfRange);
    }
}

TEST(MeshUploadValidationTest, ContentsCheckSixteenBitIndicesToo)
{
    ValidationMesh mesh{};
    UInt16 narrow[6]{ 0u, 1u, 3u, 0u, 1u, 2u };
    mesh.desc.layout.indexFormat = rendercore::IndexFormat::UInt16;
    mesh.desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(narrow), sizeof(narrow));
    EXPECT_EQ(validateMeshUpload(mesh.desc), MeshUploadError::None);

    narrow[5] = 3u;
    EXPECT_EQ(validateMeshUpload(mesh.desc), MeshUploadError::IndexOutOfRange);
}

TEST(MeshUploadValidationTest, ContentsRejectMeshletRangesAndCountsOutsideTheirBuffers)
{
    {
        ValidationMesh mesh{};
        mesh.meshlets[1].vertexOffset = 4u;   // [4, 7) is past the 6 remap entries.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.meshlets[1].triangleOffset = 6u;   // [6, 9) is past the 8 triangle bytes.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.meshlets[0].vertexCount = static_cast<UInt8>(rendercore::kMaxMeshletVertices + 1u);
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.meshlets[0].triangleCount = static_cast<UInt8>(rendercore::kMaxMeshletTriangles + 1u);
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletOutOfRange);
    }
}

TEST(MeshUploadValidationTest, ContentsRejectRemapEntriesPastTheLodAndLocalIndicesPastTheMeshlet)
{
    {
        ValidationMesh mesh{};
        mesh.meshletVertices[5] = 3u;   // LOD 1 has 3 vertices.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletVertexOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.meshletTriangles[6] = 3u;   // Meshlet 1 has 3 vertices.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletTriangleOutOfRange);
    }
}

TEST(MeshUploadValidationTest, ContentsRejectClusterDagRangesOutsideTheDag)
{
    {
        ValidationMesh mesh{};
        mesh.dagNode.childCount = 2u;   // Leaf children are groups; only 1 exists.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        ValidationMesh mesh{};
        mesh.dagNode.flags = rendercore::ClusterHierarchyNodeFlags::None;
        mesh.dagNode.childOffset = 1u;   // Internal children are nodes; only node 0 exists.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        ValidationMesh mesh{};
        mesh.dagGroup.firstCluster = 1u;
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        ValidationMesh mesh{};
        mesh.dagSourceGroup = 1u;
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
    {
        ValidationMesh mesh{};
        mesh.dagFixup.groupIndex = 1u;
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::InvalidClusterDag);
    }
}

TEST(MeshUploadValidationTest, ContentsCheckDagClustersAgainstLodZero)
{
    {
        ValidationMesh mesh{};
        mesh.dagClusterVertices[2] = 4u;   // LOD 0 has 4 vertices.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletVertexOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.dagCluster.vertexOffset = 1u;   // [1, 4) is past the 3 DAG remap entries.
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletOutOfRange);
    }
    {
        ValidationMesh mesh{};
        mesh.dagClusterTriangles[0] = 3u;
        EXPECT_EQ(validateMeshUploadContents(mesh.desc), MeshUploadError::MeshletTriangleOutOfRange);
    }
}

TEST(MeshUploadValidationTest, FullValidationReportsTheLayoutErrorBeforeScanningContents)
{
    ValidationMesh mesh{};
    mesh.indices[0] = 99u;            // A content error...
    mesh.desc.layout.lodCount = 3u;   // ...behind a layout error: the scan must not run on a bad layout.
    EXPECT_EQ(validateMeshUpload(mesh.desc), MeshUploadError::InvalidLayout);

    mesh.desc.layout.lodCount = 2u;
    EXPECT_EQ(validateMeshUpload(mesh.desc), MeshUploadError::IndexOutOfRange);
}

}   // namespace gp::renderer::tests
