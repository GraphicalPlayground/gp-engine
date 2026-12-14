// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ClusterPartitioner.hpp"
#include "AssetBlobWriter.hpp"
#include "format/AssetBlobValidation.hpp"
#include "geometry/MeshLayout.hpp"   // IWYU pragma: keep
#include "geometry/Meshlet.hpp"
#include "maths/base/Arithmetic.hpp"
#include "MeshCooker.hpp"
#include <cmath>     // IWYU pragma: keep
#include <cstring>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Unit icosphere subdivided `levels` times (`20 * 4^levels` triangles).
[[nodiscard]] MeshDescription makeIcosphere(const UInt32 levels, const bool splitHemisphereMaterials)
{
    const Float32 t = (1.0f + gp::math::sqrt(5.0f)) * 0.5f;
    MeshDescription mesh{};
    const Vec3 seeds[12]{ Vec3(-1.0f, t, 0.0f), Vec3(1.0f, t, 0.0f), Vec3(-1.0f, -t, 0.0f), Vec3(1.0f, -t, 0.0f),
                          Vec3(0.0f, -1.0f, t), Vec3(0.0f, 1.0f, t), Vec3(0.0f, -1.0f, -t), Vec3(0.0f, 1.0f, -t),
                          Vec3(t, 0.0f, -1.0f), Vec3(t, 0.0f, 1.0f), Vec3(-t, 0.0f, -1.0f), Vec3(-t, 0.0f, 1.0f) };
    for (const Vec3& seed: seeds)
    {
        mesh.positions.pushBack(seed.getSafeNormal());
    }
    const UInt32 faces[60]{ 0u, 11u, 5u,  0u, 5u,  1u, 0u, 1u, 7u, 0u, 7u,  10u, 0u, 10u, 11u, 1u, 5u, 9u, 5u, 11u,
                            4u, 11u, 10u, 2u, 10u, 7u, 6u, 7u, 1u, 8u, 3u,  9u,  4u, 3u,  4u,  2u, 3u, 2u, 6u, 3u,
                            6u, 8u,  3u,  8u, 9u,  4u, 9u, 5u, 2u, 4u, 11u, 6u,  2u, 10u, 8u,  6u, 7u, 9u, 8u, 1u };
    mesh.indices.append(faces, 60u);

    for (UInt32 level = 0u; level < levels; ++level)
    {
        gp::Vector<UInt32> next{};
        const auto midpoint = [&mesh](const UInt32 a, const UInt32 b) -> UInt32
        {
            mesh.positions.pushBack((mesh.positions[a] + mesh.positions[b]).getSafeNormal());
            return static_cast<UInt32>(mesh.positions.size() - 1u);
        };
        for (USize tri = 0u; tri < mesh.indices.size(); tri += 3u)
        {
            const UInt32 a = mesh.indices[tri];
            const UInt32 b = mesh.indices[tri + 1u];
            const UInt32 c = mesh.indices[tri + 2u];
            const UInt32 ab = midpoint(a, b);
            const UInt32 bc = midpoint(b, c);
            const UInt32 ca = midpoint(c, a);
            const UInt32 out[12]{ a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca };
            next.append(out, 12u);
        }
        mesh.indices = next;
    }
    mesh.normals = mesh.positions;

    if (splitHemisphereMaterials)
    {
        const USize triCount = mesh.indices.size() / 3u;
        mesh.triangleSections.reserve(triCount);
        for (USize tri = 0u; tri < triCount; ++tri)
        {
            const Float32 centroidY =
                (mesh.positions[mesh.indices[tri * 3u + 0u]].y + mesh.positions[mesh.indices[tri * 3u + 1u]].y +
                 mesh.positions[mesh.indices[tri * 3u + 2u]].y) /
                3.0f;
            mesh.triangleSections.pushBack(centroidY >= 0.0f ? 3u : 9u);
        }
    }
    return mesh;
}

/// @brief Cooked LOD 0 meshlet views extracted from a `GPMS` blob.
struct CookedLod0Meshlets
{
public:
    gp::Vector<UInt8> blob{};
    gp::ConstVectorView<rendercore::VertexPosition> positions{};
    gp::ConstVectorView<rendercore::Meshlet> meshlets{};
    gp::ConstVectorView<UInt32> meshletVertices{};
    gp::ConstVectorView<UInt8> meshletTriangles{};
};

void cookLod0Meshlets(const MeshDescription& desc, CookedLod0Meshlets& out)
{
    MeshCookSettings cookSettings{};
    cookSettings.maxLodCount = 1u;

    AssetBlobWriter writer(asset::AssetType::Mesh, 42u, 0u, kMeshCookerVersion);
    ASSERT_TRUE(cookMesh(desc, cookSettings, writer));
    out.blob = writer.finish();

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(out.blob, asset::AssetType::Mesh, view), asset::AssetBlobError::None);

    const gp::ConstVectorView<UInt8> posBytes =
        view.getRawChunkBytes(asset::makeVertexStreamChunk(static_cast<UInt32>(rendercore::VertexStream::Position)));
    ASSERT_TRUE(asset::viewChunkAs(posBytes, out.positions));
    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::ChunkType::Meshlets), out.meshlets));
    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::ChunkType::MeshletVertices), out.meshletVertices));
    out.meshletTriangles = view.getRawChunkBytes(asset::ChunkType::MeshletTriangles);
}

/// @brief Verifies `result` is a valid partition bijection over `[0, clusterCount)`.
void verifyPartitionBijection(const ClusterPartitionResult& result, const USize clusterCount)
{
    ASSERT_EQ(result.clusterGroupIds.size(), clusterCount);
    ASSERT_EQ(result.groupedClusterIndices.size(), clusterCount);

    gp::Vector<UInt8> seen{};
    seen.resize(clusterCount, 0u);
    UInt32 totalGrouped = 0u;

    for (USize g = 0u; g < result.groups.size(); ++g)
    {
        const ClusterPartitionGroup& group = result.groups[g];
        EXPECT_GT(group.clusterCount, 0u);
        EXPECT_EQ(group.firstCluster, totalGrouped);
        totalGrouped += group.clusterCount;
        ASSERT_LE(static_cast<USize>(group.firstCluster) + group.clusterCount, clusterCount);

        for (UInt32 k = 0u; k < group.clusterCount; ++k)
        {
            const UInt32 clusterIdx = result.groupedClusterIndices[group.firstCluster + k];
            ASSERT_LT(clusterIdx, clusterCount);
            EXPECT_EQ(result.clusterGroupIds[clusterIdx], static_cast<UInt32>(g));
            EXPECT_EQ(seen[clusterIdx], 0u);
            seen[clusterIdx] = 1u;
        }
    }
    EXPECT_EQ(totalGrouped, static_cast<UInt32>(clusterCount));
}

}   // namespace

/// @brief Verifies empty input handling and strict rejection of malformed partition settings or cluster ranges.
TEST(ClusterPartitionerTest, RejectsInvalidInputsAndHandlesEmpty)
{
    ClusterPartitionResult result{};
    ClusterPartitionSettings settings{};

    // Empty cluster list is a valid no-op.
    EXPECT_TRUE(partitionClusters({}, {}, {}, settings, result));
    EXPECT_TRUE(result.groups.isEmpty());
    EXPECT_TRUE(result.clusterGroupIds.isEmpty());
    EXPECT_EQ(result.minGroupSize, 0u);
    EXPECT_EQ(result.maxGroupSize, 0u);

    // Zero target group size is rejected.
    settings.targetGroupSize = 0u;
    EXPECT_FALSE(partitionClusters({}, {}, {}, settings, result));
    settings.targetGroupSize = 4u;

    // Zero-vertex meshlet is rejected.
    const rendercore::Meshlet emptyMeshlet{ 0u, 0u, 0u, 0u, rendercore::MeshletFlags::None, 0u };
    EXPECT_FALSE(
        partitionClusters(gp::ConstVectorView<rendercore::Meshlet>(&emptyMeshlet, 1u), {}, {}, settings, result)
    );

    // Out-of-bounds vertexOffset / vertexCount is rejected.
    const rendercore::Meshlet oobMeshlet{ 0u, 0u, 3u, 1u, rendercore::MeshletFlags::None, 0u };
    const UInt32 twoVerts[2]{ 0u, 1u };
    EXPECT_FALSE(partitionClusters(
        gp::ConstVectorView<rendercore::Meshlet>(&oobMeshlet, 1u),
        gp::ConstVectorView<UInt32>(twoVerts, 2u),
        {},
        settings,
        result
    ));

    // Vertex index exceeding supplied positions buffer is rejected.
    const UInt32 threeVerts[3]{ 0u, 1u, 5u };
    const rendercore::VertexPosition twoPos[2]{};
    EXPECT_FALSE(partitionClusters(
        gp::ConstVectorView<rendercore::Meshlet>(&oobMeshlet, 1u),
        gp::ConstVectorView<UInt32>(threeVerts, 3u),
        gp::ConstVectorView<rendercore::VertexPosition>(twoPos, 2u),
        settings,
        result
    ));
}

/// @brief Verifies `partitionClusters` on a subdivided icosphere produces balanced group sizes and significantly
///        reduces cross-group shared boundary edges compared to non-graph-aware grouping.
TEST(ClusterPartitionerTest, IcosphereMeshletsBalancedGroupsAndReducedSharedBoundary)
{
    const MeshDescription ico = makeIcosphere(4u, false);   // 5120 triangles -> ~42-50 meshlets
    CookedLod0Meshlets cooked{};
    cookLod0Meshlets(ico, cooked);
    ASSERT_GT(cooked.meshlets.size(), 24u);

    // Partition with target group size 4 (Phase 10 DAG minimum fan-in).
    ClusterPartitionSettings settings4{};
    settings4.targetGroupSize = 4u;
    ClusterPartitionResult result4{};
    ASSERT_TRUE(partitionClusters(cooked.meshlets, cooked.meshletVertices, cooked.positions, settings4, result4));
    verifyPartitionBijection(result4, cooked.meshlets.size());

    ASSERT_GT(result4.groups.size(), 4u);
    EXPECT_GE(result4.minGroupSize, 2u);
    EXPECT_LE(result4.maxGroupSize, 8u);

    const ClusterPartitionBoundaryStats stats4 = computeClusterPartitionBoundaryStats(
        cooked.meshlets, cooked.meshletVertices, cooked.meshletTriangles, result4.clusterGroupIds
    );
    EXPECT_GT(stats4.totalInterClusterEdges, 0u);
    EXPECT_GT(stats4.intraGroupSharedEdges, 0u);
    EXPECT_EQ(stats4.crossGroupBoundaryEdges + stats4.intraGroupSharedEdges, stats4.totalInterClusterEdges);

    // Compare against a non-local strided grouping with the exact same group count.
    gp::Vector<UInt32> stridedGroups{};
    stridedGroups.resize(cooked.meshlets.size(), 0u);
    const UInt32 groupCount4 = static_cast<UInt32>(result4.groups.size());
    for (USize i = 0u; i < cooked.meshlets.size(); ++i)
    {
        stridedGroups[i] = static_cast<UInt32>(i) % groupCount4;
    }
    const ClusterPartitionBoundaryStats stridedStats = computeClusterPartitionBoundaryStats(
        cooked.meshlets, cooked.meshletVertices, cooked.meshletTriangles, stridedGroups
    );
    EXPECT_EQ(stridedStats.totalInterClusterEdges, stats4.totalInterClusterEdges);
    EXPECT_LT(stats4.crossGroupBoundaryEdges, stridedStats.crossGroupBoundaryEdges);
    EXPECT_LT(stats4.boundaryCutRatio, 0.70f);

    // Partition with target group size 8 (Phase 10 DAG upper fan-in): larger coherent groups absorb even more edges.
    ClusterPartitionSettings settings8{};
    settings8.targetGroupSize = 8u;
    ClusterPartitionResult result8{};
    ASSERT_TRUE(partitionClusters(cooked.meshlets, cooked.meshletVertices, cooked.positions, settings8, result8));
    verifyPartitionBijection(result8, cooked.meshlets.size());
    EXPECT_GE(result8.minGroupSize, 3u);
    EXPECT_LE(result8.maxGroupSize, 16u);

    const ClusterPartitionBoundaryStats stats8 = computeClusterPartitionBoundaryStats(
        cooked.meshlets, cooked.meshletVertices, cooked.meshletTriangles, result8.clusterGroupIds
    );
    EXPECT_LT(stats8.boundaryCutRatio, stats4.boundaryCutRatio);
}

/// @brief Verifies `respectMaterialSlots = true` never merges clusters from different material slots into one group.
TEST(ClusterPartitionerTest, RespectsMaterialSlotBoundaries)
{
    const MeshDescription ico = makeIcosphere(3u, true);   // 1280 triangles split across material slots 3 and 9
    CookedLod0Meshlets cooked{};
    cookLod0Meshlets(ico, cooked);
    ASSERT_GT(cooked.meshlets.size(), 8u);

    ClusterPartitionSettings settings{};
    settings.targetGroupSize = 4u;
    settings.respectMaterialSlots = true;

    ClusterPartitionResult result{};
    ASSERT_TRUE(partitionClusters(cooked.meshlets, cooked.meshletVertices, cooked.positions, settings, result));
    verifyPartitionBijection(result, cooked.meshlets.size());

    bool sawMat3 = false;
    bool sawMat9 = false;
    for (USize g = 0u; g < result.groups.size(); ++g)
    {
        const ClusterPartitionGroup& group = result.groups[g];
        if (group.materialSlot == 3u)
        {
            sawMat3 = true;
        }
        else if (group.materialSlot == 9u)
        {
            sawMat9 = true;
        }
        for (UInt32 k = 0u; k < group.clusterCount; ++k)
        {
            const UInt32 clusterIdx = result.groupedClusterIndices[group.firstCluster + k];
            EXPECT_EQ(cooked.meshlets[clusterIdx].materialSlot, group.materialSlot);
        }
    }
    EXPECT_TRUE(sawMat3);
    EXPECT_TRUE(sawMat9);

    // Also verify `respectMaterialSlots = false` succeeds cleanly and preserves partition bijection.
    settings.respectMaterialSlots = false;
    ClusterPartitionResult mergedResult{};
    ASSERT_TRUE(partitionClusters(cooked.meshlets, cooked.meshletVertices, cooked.positions, settings, mergedResult));
    verifyPartitionBijection(mergedResult, cooked.meshlets.size());
}

}   // namespace gp::cooker::tests
