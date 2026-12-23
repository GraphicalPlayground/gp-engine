// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ClusterDagCooker.hpp"
#include "../private/TriangleDistance.hpp"
#include "AssetBlobWriter.hpp"
#include "containers/maps/Map.hpp"
#include "format/AssetBlobValidation.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "threading/jobs/JobSystem.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Builds a welded closed 2-manifold unit icosphere (`20 * 4^levels` triangles, zero duplicate vertices).
void makeWeldedIcosphere(
    const UInt32 levels, gp::Vector<rendercore::VertexPosition>& outPositions, gp::Vector<UInt32>& outIndices
)
{
    outPositions.clear();
    outIndices.clear();

    const Float32 t = (1.0f + gp::math::sqrt(5.0f)) * 0.5f;
    const Vec3 seeds[12]{ Vec3(-1.0f, t, 0.0f), Vec3(1.0f, t, 0.0f), Vec3(-1.0f, -t, 0.0f), Vec3(1.0f, -t, 0.0f),
                          Vec3(0.0f, -1.0f, t), Vec3(0.0f, 1.0f, t), Vec3(0.0f, -1.0f, -t), Vec3(0.0f, 1.0f, -t),
                          Vec3(t, 0.0f, -1.0f), Vec3(t, 0.0f, 1.0f), Vec3(-t, 0.0f, -1.0f), Vec3(-t, 0.0f, 1.0f) };
    for (const Vec3& seed: seeds)
    {
        outPositions.pushBack(seed.getSafeNormal());
    }
    const UInt32 faces[60]{ 0u, 11u, 5u,  0u, 5u,  1u, 0u, 1u, 7u, 0u, 7u,  10u, 0u, 10u, 11u, 1u, 5u, 9u, 5u, 11u,
                            4u, 11u, 10u, 2u, 10u, 7u, 6u, 7u, 1u, 8u, 3u,  9u,  4u, 3u,  4u,  2u, 3u, 2u, 6u, 3u,
                            6u, 8u,  3u,  8u, 9u,  4u, 9u, 5u, 2u, 4u, 11u, 6u,  2u, 10u, 8u,  6u, 7u, 9u, 8u, 1u };
    outIndices.append(faces, 60u);

    for (UInt32 level = 0u; level < levels; ++level)
    {
        gp::Map<UInt64, UInt32> midpointCache{};
        const auto getMidpoint = [&outPositions, &midpointCache](const UInt32 a, const UInt32 b) -> UInt32
        {
            const UInt32 lo = (a < b) ? a : b;
            const UInt32 hi = (a < b) ? b : a;
            const UInt64 key = (static_cast<UInt64>(lo) << 32u) | static_cast<UInt64>(hi);
            const auto it = midpointCache.find(key);
            if (it != midpointCache.end())
            {
                return it->second;
            }
            const UInt32 idx = static_cast<UInt32>(outPositions.size());
            outPositions.pushBack((outPositions[a] + outPositions[b]).getSafeNormal());
            midpointCache.emplace(key, idx);
            return idx;
        };

        gp::Vector<UInt32> next{};
        next.reserve(outIndices.size() * 4u);
        for (USize tri = 0u; tri < outIndices.size(); tri += 3u)
        {
            const UInt32 a = outIndices[tri + 0u];
            const UInt32 b = outIndices[tri + 1u];
            const UInt32 c = outIndices[tri + 2u];
            const UInt32 ab = getMidpoint(a, b);
            const UInt32 bc = getMidpoint(b, c);
            const UInt32 ca = getMidpoint(c, a);
            const UInt32 out[12]{ a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca };
            next.append(out, 12u);
        }
        outIndices = next;
    }
}

/// @brief Counts open/unmatched boundary edges (incidence != 2) across a selected set of clusters on a closed manifold.
[[nodiscard]] UInt32
    countBoundaryCracksInCut(const ClusterDagData& dag, const gp::ConstVectorView<UInt32> selectedClusters)
{
    gp::Vector<UInt64> edges{};
    for (USize i = 0u; i < selectedClusters.size(); ++i)
    {
        const rendercore::Meshlet& m = dag.clusters[selectedClusters[i]];
        for (UInt32 t = 0u; t < m.triangleCount; ++t)
        {
            const USize base = static_cast<USize>(m.triangleOffset) + static_cast<USize>(t) * 3u;
            const UInt32 v0 = dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 0u]];
            const UInt32 v1 = dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 1u]];
            const UInt32 v2 = dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 2u]];
            const auto pushEdge = [&edges](const UInt32 a, const UInt32 b) -> void
            {
                const UInt32 lo = (a < b) ? a : b;
                const UInt32 hi = (a < b) ? b : a;
                edges.pushBack((static_cast<UInt64>(lo) << 32u) | static_cast<UInt64>(hi));
            };
            pushEdge(v0, v1);
            pushEdge(v1, v2);
            pushEdge(v2, v0);
        }
    }

    if (edges.isEmpty())
    {
        return 1u;
    }

    edges.sort();

    UInt32 badEdges = 0u;
    USize i = 0u;
    while (i < edges.size())
    {
        const UInt64 key = edges[i];
        UInt32 count = 0u;
        while (i < edges.size() && edges[i] == key)
        {
            ++count;
            ++i;
        }
        if (count != 2u)
        {
            ++badEdges;
        }
    }
    return badEdges;
}

}   // namespace

/// @brief Verifies malformed inputs and truncated serialized chunks are cleanly rejected.
TEST(ClusterDagCookerTest, RejectsInvalidInputs)
{
    ClusterDagData dag{};
    ClusterDagCookSettings settings{};

    EXPECT_FALSE(buildClusterDag({}, {}, {}, settings, dag));

    const rendercore::VertexPosition triPos[3]{
        Vec3{ 0.0f, 0.0f, 0.0f },
        Vec3{ 1.0f, 0.0f, 0.0f },
        Vec3{ 0.0f, 1.0f, 0.0f }
    };
    const UInt32 badCount[2]{ 0u, 1u };
    EXPECT_FALSE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(triPos, 3u),
        gp::ConstVectorView<UInt32>(badCount, 2u),
        {},
        settings,
        dag
    ));

    const UInt32 oobIdx[3]{ 0u, 1u, 9u };
    EXPECT_FALSE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(triPos, 3u),
        gp::ConstVectorView<UInt32>(oobIdx, 3u),
        {},
        settings,
        dag
    ));

    const UInt32 validIdx[3]{ 0u, 1u, 2u };
    settings.targetGroupSize = 1u;
    EXPECT_FALSE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(triPos, 3u),
        gp::ConstVectorView<UInt32>(validIdx, 3u),
        {},
        settings,
        dag
    ));

    // Truncated bytes fail deserialization.
    const UInt8 tinyBytes[8]{};
    EXPECT_FALSE(deserializeClusterDag(gp::ConstVectorView<UInt8>(tinyBytes, 8u), dag));
}

/// @brief Verifies the Cluster DAG converges to 1 root cluster and enforces strict monotonic error metrics.
TEST(ClusterDagCookerTest, IcosphereDagReachesSingleRootWithStrictMonotonicErrors)
{
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<UInt32> indices{};
    makeWeldedIcosphere(4u, positions, indices);   // 5120 triangles

    ClusterDagCookSettings settings{};
    settings.targetGroupSize = 4u;
    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, settings, dag));

    // Must have multiple DAG levels converging to a single root cluster.
    EXPECT_GE(dag.header.maxLodLevel, 2u);
    ASSERT_LT(dag.header.rootGroupIndex, dag.groups.size());
    const rendercore::ClusterGroup& rootGroup = dag.groups[dag.header.rootGroupIndex];
    EXPECT_EQ(rootGroup.clusterCount, 1u);
    EXPECT_EQ(rootGroup.lodLevel, static_cast<UInt16>(dag.header.maxLodLevel));
    EXPECT_FLOAT_EQ(rootGroup.parentError, rendercore::kClusterDagInfiniteError);
    EXPECT_GT(rootGroup.clusterError, 0.0f);

    // Every group must satisfy `parentError > clusterError >= 0`, and every parent cluster must strictly exceed its
    // child group's error.
    for (USize g = 0u; g < dag.groups.size(); ++g)
    {
        const rendercore::ClusterGroup& grp = dag.groups[g];
        EXPECT_TRUE(rendercore::isClusterErrorMonotonic(grp));
        EXPECT_GT(grp.parentError, grp.clusterError);
        ASSERT_LE(static_cast<USize>(grp.firstCluster) + grp.clusterCount, dag.clusters.size());

        for (UInt32 c = 0u; c < grp.clusterCount; ++c)
        {
            const UInt32 clusterIdx = grp.firstCluster + c;
            const UInt32 srcGroup = dag.clusterSourceGroups[clusterIdx];
            if (grp.lodLevel == 0u)
            {
                EXPECT_EQ(srcGroup, kClusterDagLeafSourceGroup);
                EXPECT_FLOAT_EQ(grp.clusterError, 0.0f);
            }
            else
            {
                ASSERT_LT(srcGroup, dag.groups.size());
                EXPECT_GE(grp.clusterError, dag.groups[srcGroup].parentError);
                EXPECT_GT(grp.parentError, dag.groups[srcGroup].parentError);
            }
        }
    }

    // BVH root must be index 0 and enclose all child error ranges.
    ASSERT_FALSE(dag.nodes.isEmpty());
    EXPECT_EQ(dag.header.rootNodeIndex, 0u);
    EXPECT_FLOAT_EQ(dag.nodes[0u].maxParentError, rendercore::kClusterDagInfiniteError);
}

/// @brief Verifies zero boundary cracks (0 open/unmatched edges) across uniform distances and mixed-LOD close-up cuts.
TEST(ClusterDagCookerTest, ZeroBoundaryCracksAcrossEveryValidLodCut)
{
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<UInt32> indices{};
    makeWeldedIcosphere(4u, positions, indices);   // 5120 triangles, closed manifold

    ClusterDagCookSettings settings{};
    settings.targetGroupSize = 4u;
    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, settings, dag));

    constexpr Float32 kProjScale = 540.0f;   // 1080p, 90-deg vertical FOV
    constexpr Float32 kPixelThreshold = 1.0f;

    // 1. Uniform distance sweep from inside the sphere (all leaves) to far away (1 root cluster).
    const Float32 distances[12]{ 0.5f, 1.05f, 1.5f, 2.5f, 4.0f, 7.0f, 12.0f, 25.0f, 50.0f, 120.0f, 300.0f, 1000.0f };
    gp::Vector<UInt32> selected{};
    UInt32 nearCount = 0u;
    UInt32 farCount = 0u;

    for (USize i = 0u; i < 12u; ++i)
    {
        selectClusterDagCut(dag, Vec3{ 0.0f, 0.0f, distances[i] }, kProjScale, kPixelThreshold, selected);
        ASSERT_FALSE(selected.isEmpty()) << "distance=" << distances[i];
        EXPECT_EQ(countBoundaryCracksInCut(dag, selected), 0u) << "distance=" << distances[i];
        if (i == 0u)
        {
            nearCount = static_cast<UInt32>(selected.size());
        }
        if (i == 11u)
        {
            farCount = static_cast<UInt32>(selected.size());
        }
    }
    EXPECT_GT(nearCount, 20u);
    EXPECT_EQ(farCount, 1u);

    // 2. Off-axis close-up cameras that force mixed LOD levels simultaneously across the sphere.
    const Vec3 mixedCameras[4]{
        Vec3{  0.0f, 1.25f,  0.0f },
        Vec3{  1.3f,  0.4f,  0.2f },
        Vec3{ -0.9f, -1.1f,  0.8f },
        Vec3{  0.2f,  0.1f, -1.6f },
    };
    const Float32 mixedThresholds[3]{ 0.5f, 2.0f, 6.0f };
    bool observedMixedLodCut = false;

    for (const Vec3& cam: mixedCameras)
    {
        for (const Float32 thresh: mixedThresholds)
        {
            selectClusterDagCut(dag, cam, kProjScale, thresh, selected);
            ASSERT_FALSE(selected.isEmpty());
            EXPECT_EQ(countBoundaryCracksInCut(dag, selected), 0u);

            // Check whether this cut spans multiple DAG levels simultaneously.
            bool hasLeaf = false;
            bool hasNonLeaf = false;
            for (USize s = 0u; s < selected.size(); ++s)
            {
                if (dag.clusterSourceGroups[selected[s]] == kClusterDagLeafSourceGroup)
                {
                    hasLeaf = true;
                }
                else
                {
                    hasNonLeaf = true;
                }
            }
            if (hasLeaf && hasNonLeaf)
            {
                observedMixedLodCut = true;
            }
        }
    }
    EXPECT_TRUE(observedMixedLodCut);
}

/// @brief Verifies `ClusterDag` serialization and round-trip through an `AssetBlobWriter` `ChunkType::ClusterDag`
/// chunk.
TEST(ClusterDagCookerTest, SerializesAndRoundTripsThroughAssetBlobClusterDagChunk)
{
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<UInt32> indices{};
    makeWeldedIcosphere(3u, positions, indices);   // 1280 triangles

    ClusterDagData original{};
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, original));

    AssetBlobWriter writer(asset::AssetType::Mesh, 99u, 0x1234u, 3u);
    ASSERT_TRUE(writeClusterDagChunk(original, writer));
    const gp::Vector<UInt8> blob = writer.finish();

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(blob, asset::AssetType::Mesh, view), asset::AssetBlobError::None);
    const gp::ConstVectorView<UInt8> chunkBytes = view.getRawChunkBytes(asset::ChunkType::ClusterDag);
    ASSERT_FALSE(chunkBytes.isEmpty());

    ClusterDagData roundTrip{};
    ASSERT_TRUE(deserializeClusterDag(chunkBytes, roundTrip));

    EXPECT_EQ(gp::memory::compareMemory(&original.header, &roundTrip.header, sizeof(original.header)), 0);
    EXPECT_EQ(original.nodes.size(), roundTrip.nodes.size());
    EXPECT_EQ(original.groups.size(), roundTrip.groups.size());
    EXPECT_EQ(original.clusters.size(), roundTrip.clusters.size());
    EXPECT_EQ(original.clusterBounds.size(), roundTrip.clusterBounds.size());
    EXPECT_EQ(original.clusterSourceGroups.size(), roundTrip.clusterSourceGroups.size());
    EXPECT_EQ(original.clusterVertices.size(), roundTrip.clusterVertices.size());
    EXPECT_EQ(original.clusterTriangles.size(), roundTrip.clusterTriangles.size());

    EXPECT_EQ(
        gp::memory::compareMemory(
            original.groups.data(), roundTrip.groups.data(), original.groups.size() * sizeof(rendercore::ClusterGroup)
        ),
        0
    );
    EXPECT_EQ(
        gp::memory::compareMemory(
            original.nodes.data(),
            roundTrip.nodes.data(),
            original.nodes.size() * sizeof(rendercore::ClusterHierarchyNode)
        ),
        0
    );
}

/// @brief Verifies the DAG does not depend on the thread count.
TEST(ClusterDagCookerTest, ParallelBuildMatchesSerialBuild)
{
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<UInt32> indices{};
    makeWeldedIcosphere(5u, positions, indices);

    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 4u;
    gp::thread::JobSystem jobSystem{};
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
    ClusterDagData serial{};
    ClusterDagData parallel{};
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, serial));
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, parallel, {}, &jobSystem));
    jobSystem.shutdown();

    gp::Vector<UInt8> serialBytes{};
    gp::Vector<UInt8> parallelBytes{};
    ASSERT_TRUE(serializeClusterDag(serial, serialBytes));
    ASSERT_TRUE(serializeClusterDag(parallel, parallelBytes));
    EXPECT_TRUE(serialBytes == parallelBytes);
}

/// @brief A flat surface with varying normals loses no shape when simplified, so only normals can report its error.
TEST(ClusterDagCookerTest, NormalChangesCountTowardsClusterError)
{
    constexpr UInt32 kSide = 33u;
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<math::Vector3F> normals{};
    gp::Vector<UInt32> indices{};
    for (UInt32 y = 0u; y < kSide; ++y)
    {
        for (UInt32 x = 0u; x < kSide; ++x)
        {
            positions.pushBack(
                rendercore::VertexPosition{ static_cast<Float32>(x) * 0.1f, 0.0f, static_cast<Float32>(y) * 0.1f }
            );
            const Float32 tiltX = 0.6f * std::sin(static_cast<Float32>(x) * 0.8f);
            const Float32 tiltZ = 0.6f * std::sin(static_cast<Float32>(y) * 0.8f);
            normals.pushBack(math::Vector3F{ tiltX, 1.0f, tiltZ }.getSafeNormal());
        }
    }
    for (UInt32 y = 0u; y + 1u < kSide; ++y)
    {
        for (UInt32 x = 0u; x + 1u < kSide; ++x)
        {
            const UInt32 v = y * kSide + x;
            const UInt32 quad[6]{ v, v + kSide, v + 1u, v + 1u, v + kSide, v + kSide + 1u };
            indices.append(quad, 6u);
        }
    }

    ClusterDagData shapeOnly{};
    ClusterDagData withNormals{};
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, shapeOnly));
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, withNormals, normals));
    ASSERT_LT(shapeOnly.header.rootGroupIndex, shapeOnly.groups.size());
    ASSERT_LT(withNormals.header.rootGroupIndex, withNormals.groups.size());
    EXPECT_GT(
        withNormals.groups[withNormals.header.rootGroupIndex].clusterError,
        shapeOnly.groups[shapeOnly.header.rootGroupIndex].clusterError + 0.01f
    );
    for (const rendercore::ClusterGroup& group: withNormals.groups)
    {
        EXPECT_TRUE(rendercore::isClusterErrorMonotonic(group));
    }

    normals.popBack();
    EXPECT_FALSE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, withNormals, normals));
}

/// @brief Cutting pieces off a flat wall keeps its plane, but every lost corner must lie within the reported error.
TEST(ClusterDagCookerTest, FlatWallPanelsStayWithinReportedClusterError)
{
    // Separate 1.4 x 1.9 panels with a slightly arched top: a shape found on Bistro facades.
    constexpr UInt32 kPanelCount = 16u;
    constexpr UInt32 kColumns = 6u;
    constexpr Float32 kColumnX[kColumns]{ 0.0f, 0.282f, 0.564f, 0.846f, 1.128f, 1.41f };
    constexpr Float32 kColumnTop[kColumns]{ 1.74f, 1.8424f, 1.8936f, 1.8936f, 1.8424f, 1.74f };
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<math::Vector3F> normals{};
    gp::Vector<UInt32> indices{};
    for (UInt32 panel = 0u; panel < kPanelCount; ++panel)
    {
        const Float32 x = static_cast<Float32>(panel % 3u) * 2.51f;
        const Float32 y = static_cast<Float32>(panel / 3u) * 3.0f;
        for (UInt32 column = 0u; column < kColumns; ++column)
        {
            const UInt32 v = static_cast<UInt32>(positions.size());
            positions.pushBack(rendercore::VertexPosition{ x + kColumnX[column], y, 0.0f });
            positions.pushBack(rendercore::VertexPosition{ x + kColumnX[column], y + kColumnTop[column], 0.0f });
            normals.pushBack(math::Vector3F{ 0.0f, 0.0f, 1.0f });
            normals.pushBack(math::Vector3F{ 0.0f, 0.0f, 1.0f });
            if (column + 1u < kColumns)
            {
                const UInt32 quad[6]{ v, v + 2u, v + 1u, v + 1u, v + 2u, v + 3u };
                indices.append(quad, 6u);
            }
        }
    }

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(positions, indices, {}, ClusterDagCookSettings{}, dag, normals));

    // Losing a whole panel counts as its width (area over diagonal), not as the distance to the next panel.
    constexpr Float32 kPanelWidth = 1.0f;
    const auto getCorner = [&dag, &positions](const rendercore::Meshlet& cluster, const UInt32 corner) -> math::Vector3F
    {
        const UInt32 local = dag.clusterTriangles[cluster.triangleOffset + corner];
        const rendercore::VertexPosition& p = positions[dag.clusterVertices[cluster.vertexOffset + local]];
        return math::Vector3F{ p.x, p.y, p.z };
    };
    for (USize g = 0u; g < dag.groups.size(); ++g)
    {
        const rendercore::ClusterGroup& group = dag.groups[g];
        Float32 largestDistance = 0.0f;
        for (UInt32 c = 0u; c < group.clusterCount; ++c)
        {
            const rendercore::Meshlet& source = dag.clusters[group.firstCluster + c];
            for (UInt32 k = 0u; k < source.triangleCount * 3u; ++k)
            {
                const math::Vector3F point = getCorner(source, k);
                Float32 closest = kPanelWidth;
                for (USize p = 0u; p < dag.clusters.size(); ++p)
                {
                    const rendercore::Meshlet& parent = dag.clusters[p];
                    for (UInt32 t = 0u; t < parent.triangleCount && dag.clusterSourceGroups[p] == g; ++t)
                    {
                        ClosestFeature feature = ClosestFeature::Face;
                        const math::Vector3F onParent = closestPointOnTriangle(
                            point,
                            getCorner(parent, t * 3u),
                            getCorner(parent, t * 3u + 1u),
                            getCorner(parent, t * 3u + 2u),
                            feature
                        );
                        closest = gp::math::min(closest, (point - onParent).length());
                    }
                }
                largestDistance = gp::math::max(largestDistance, closest);
            }
        }
        EXPECT_GE(group.parentError + 0.01f, largestDistance) << "group " << g << ", LOD " << group.lodLevel;
    }
}

}   // namespace gp::cooker::tests
