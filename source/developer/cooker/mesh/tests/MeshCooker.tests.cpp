// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "MeshCooker.hpp"
#include "ClusterDagCooker.hpp"
#include "ClusterPageCooker.hpp"
#include "format/AssetBlobValidation.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexPacking.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

using Vec2 = math::Vector2<Float32>;
using Vec3 = math::Vector3<Float32>;

/// @brief Unit cube as 36 unindexed corners with per-face UVs and no normals (the cooker makes flat ones).
MeshDescription makeCube(const bool splitSections)
{
    const Vec3 corners[8]{ Vec3(-1, -1, -1), Vec3(1, -1, -1), Vec3(1, 1, -1), Vec3(-1, 1, -1),
                           Vec3(-1, -1, 1),  Vec3(1, -1, 1),  Vec3(1, 1, 1),  Vec3(-1, 1, 1) };
    const UInt32 faces[6][4]{
        { 0, 3, 2, 1 },
        { 4, 5, 6, 7 },
        { 0, 1, 5, 4 },
        { 2, 3, 7, 6 },
        { 1, 2, 6, 5 },
        { 0, 4, 7, 3 }
    };
    const Vec2 faceUVs[4]{ Vec2(0, 0), Vec2(1, 0), Vec2(1, 1), Vec2(0, 1) };
    const UInt32 quad[6]{ 0, 1, 2, 0, 2, 3 };

    MeshDescription mesh{};
    for (UInt32 face = 0u; face < 6u; ++face)
    {
        for (const UInt32 corner: quad)
        {
            mesh.indices.pushBack(static_cast<UInt32>(mesh.positions.size()));
            mesh.positions.pushBack(corners[faces[face][corner]]);
            mesh.uv0.pushBack(faceUVs[corner]);
        }
        if (splitSections)
        {
            mesh.triangleSections.pushBack(face < 3u ? 7u : 2u);
            mesh.triangleSections.pushBack(face < 3u ? 7u : 2u);
        }
    }
    return mesh;
}

/// @brief Unit icosphere (icosahedron subdivided `levels` times), smooth normals, no UVs.
MeshDescription makeIcosphere(const UInt32 levels)
{
    const Float32 t = (1.0f + gp::math::sqrt(5.0f)) * 0.5f;
    MeshDescription mesh{};
    const Vec3 seeds[12]{ Vec3(-1, t, 0), Vec3(1, t, 0), Vec3(-1, -t, 0), Vec3(1, -t, 0),
                          Vec3(0, -1, t), Vec3(0, 1, t), Vec3(0, -1, -t), Vec3(0, 1, -t),
                          Vec3(t, 0, -1), Vec3(t, 0, 1), Vec3(-t, 0, -1), Vec3(-t, 0, 1) };
    for (const Vec3& seed: seeds)
    {
        mesh.positions.pushBack(seed.getSafeNormal());
    }
    const UInt32 faces[60]{ 0, 11, 5,  0, 5,  1, 0, 1, 7, 0, 7,  10, 0, 10, 11, 1, 5, 9, 5, 11,
                            4, 11, 10, 2, 10, 7, 6, 7, 1, 8, 3,  9,  4, 3,  4,  2, 3, 2, 6, 3,
                            6, 8,  3,  8, 9,  4, 9, 5, 2, 4, 11, 6,  2, 10, 8,  6, 7, 9, 8, 1 };
    mesh.indices.append(faces, 60u);

    for (UInt32 level = 0u; level < levels; ++level)
    {
        gp::Vector<UInt32> next{};
        const auto midpoint = [&mesh](const UInt32 a, const UInt32 b) -> UInt32
        {
            // Duplicates are fine: the cooker's weld merges them, which the test checks.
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
    mesh.normals = mesh.positions;   // Unit sphere: the normal is the position.
    return mesh;
}

/// @brief Typed views of a cooked `GPMS` blob, after every consistency check a loader would make.
struct CookedMesh
{
    gp::Vector<UInt8> blob{};
    rendercore::MeshLayoutHeader header{};
    gp::ConstVectorView<rendercore::MeshLod> lods{};
    gp::ConstVectorView<rendercore::MeshSection> sections{};
    gp::ConstVectorView<rendercore::VertexPosition> positions{};
    gp::ConstVectorView<rendercore::Meshlet> meshlets{};
    gp::ConstVectorView<rendercore::MeshletBounds> meshletBounds{};
    gp::ConstVectorView<UInt32> meshletVertices{};
    gp::ConstVectorView<UInt8> meshletTriangles{};
    gp::Vector<UInt32> indices{};
};

/// @brief Cooks a mesh and checks the blob layout: chunk sizes match the header, every range nests in its parent.
void cookAndValidate(const MeshDescription& mesh, const MeshCookSettings& settings, CookedMesh& out)
{
    AssetBlobWriter writer(asset::AssetType::Mesh, 1u, 0u, kMeshCookerVersion);
    ASSERT_TRUE(cookMesh(mesh, settings, writer));
    out.blob = writer.finish();

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(out.blob, asset::AssetType::Mesh, view), asset::AssetBlobError::None);

    const gp::ConstVectorView<UInt8> layout = view.getRawChunkBytes(asset::ChunkType::MeshLayout);
    ASSERT_GE(layout.size(), sizeof(rendercore::MeshLayoutHeader));
    gp::memory::copyMemory(&out.header, layout.data(), sizeof(out.header));
    const rendercore::MeshLayoutHeader& header = out.header;
    ASSERT_EQ(
        layout.size(),
        sizeof(header) + header.lodCount * sizeof(rendercore::MeshLod) +
            header.sectionCount * sizeof(rendercore::MeshSection)
    );
    out.lods = gp::ConstVectorView<rendercore::MeshLod>(
        reinterpret_cast<const rendercore::MeshLod*>(layout.data() + sizeof(header)), header.lodCount
    );
    out.sections = gp::ConstVectorView<rendercore::MeshSection>(
        reinterpret_cast<const rendercore::MeshSection*>(
            layout.data() + sizeof(header) + header.lodCount * sizeof(rendercore::MeshLod)
        ),
        header.sectionCount
    );

    const auto streamBytes = [&view](const rendercore::VertexStream stream) -> gp::ConstVectorView<UInt8>
    {
        return view.getRawChunkBytes(asset::makeVertexStreamChunk(static_cast<UInt32>(stream)));
    };
    ASSERT_TRUE(asset::viewChunkAs(streamBytes(rendercore::VertexStream::Position), out.positions));
    EXPECT_EQ(out.positions.size(), header.vertexCount);
    EXPECT_EQ(
        streamBytes(rendercore::VertexStream::TangentFrame).size(),
        header.vertexCount * sizeof(rendercore::VertexTangentFrame)
    );
    EXPECT_EQ(streamBytes(rendercore::VertexStream::UV0).size(), header.vertexCount * sizeof(rendercore::VertexUV));

    const gp::ConstVectorView<UInt8> indexBytes = view.getRawChunkBytes(asset::ChunkType::IndexBuffer);
    ASSERT_EQ(indexBytes.size(), header.indexCount * rendercore::getIndexStride(header.indexFormat));
    for (UInt32 i = 0u; i < header.indexCount; ++i)
    {
        if (header.indexFormat == rendercore::IndexFormat::UInt16)
        {
            out.indices.pushBack(reinterpret_cast<const UInt16*>(indexBytes.data())[i]);
        }
        else
        {
            out.indices.pushBack(reinterpret_cast<const UInt32*>(indexBytes.data())[i]);
        }
    }

    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::ChunkType::Meshlets), out.meshlets));
    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::ChunkType::MeshletBounds), out.meshletBounds));
    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::ChunkType::MeshletVertices), out.meshletVertices));
    out.meshletTriangles = view.getRawChunkBytes(asset::ChunkType::MeshletTriangles);
    EXPECT_EQ(out.meshlets.size(), header.meshletCount);
    EXPECT_EQ(out.meshletBounds.size(), header.meshletCount);
    EXPECT_EQ(out.meshletVertices.size(), header.meshletVertexCount);
    EXPECT_EQ(out.meshletTriangles.size(), header.meshletTriangleByteCount);

    // Every LOD range is inside the mesh, every section inside its LOD, every index inside the LOD's vertices.
    for (const rendercore::MeshLod& lod: out.lods)
    {
        ASSERT_LE(lod.firstVertex + lod.vertexCount, header.vertexCount);
        ASSERT_LE(lod.firstIndex + lod.indexCount, header.indexCount);
        ASSERT_LE(lod.firstMeshlet + lod.meshletCount, header.meshletCount);
        ASSERT_LE(lod.firstSection + lod.sectionCount, header.sectionCount);
        EXPECT_EQ(lod.indexCount % 3u, 0u);
        for (UInt32 i = 0u; i < lod.indexCount; ++i)
        {
            ASSERT_LT(out.indices[lod.firstIndex + i], lod.vertexCount);
        }
        UInt32 sectionIndexTotal = 0u;
        for (UInt32 s = 0u; s < lod.sectionCount; ++s)
        {
            const rendercore::MeshSection& section = out.sections[lod.firstSection + s];
            EXPECT_GE(section.firstIndex, lod.firstIndex);
            EXPECT_LE(section.firstIndex + section.indexCount, lod.firstIndex + lod.indexCount);
            EXPECT_GE(section.firstMeshlet, lod.firstMeshlet);
            EXPECT_LE(section.firstMeshlet + section.meshletCount, lod.firstMeshlet + lod.meshletCount);
            sectionIndexTotal += section.indexCount;
        }
        EXPECT_EQ(sectionIndexTotal, lod.indexCount);
    }
}

/// @brief Checks meshlet limits and that each meshlet's sphere holds its vertices, for every LOD.
void expectMeshletsValid(const CookedMesh& mesh)
{
    for (USize lodIndex = 0u; lodIndex < mesh.lods.size(); ++lodIndex)
    {
        const rendercore::MeshLod& lod = mesh.lods[lodIndex];
        const rendercore::MeshletFlags expectedFlags =
            (lodIndex == 0u) ? rendercore::MeshletFlags::LeafCluster : rendercore::MeshletFlags::None;

        for (UInt32 s = 0u; s < lod.sectionCount; ++s)
        {
            const rendercore::MeshSection& section = mesh.sections[lod.firstSection + s];
            for (UInt32 m = 0u; m < section.meshletCount; ++m)
            {
                const rendercore::Meshlet& meshlet = mesh.meshlets[section.firstMeshlet + m];
                EXPECT_EQ(meshlet.materialSlot, section.materialSlot);
                EXPECT_EQ(meshlet.flags, expectedFlags);
            }
        }

        UInt32 triangleTotal = 0u;
        for (UInt32 m = 0u; m < lod.meshletCount; ++m)
        {
            const rendercore::Meshlet& meshlet = mesh.meshlets[lod.firstMeshlet + m];
            const rendercore::MeshletBounds& bounds = mesh.meshletBounds[lod.firstMeshlet + m];
            ASSERT_GT(meshlet.vertexCount, 0u);
            ASSERT_LE(meshlet.vertexCount, rendercore::kMaxMeshletVertices);
            ASSERT_LE(meshlet.triangleCount, rendercore::kMaxMeshletTriangles);
            ASSERT_EQ(meshlet.triangleOffset % rendercore::kMeshletTriangleAlignment, 0u);
            ASSERT_LE(meshlet.vertexOffset + meshlet.vertexCount, mesh.meshletVertices.size());
            ASSERT_LE(
                meshlet.triangleOffset + static_cast<UInt32>(meshlet.triangleCount) * 3u, mesh.meshletTriangles.size()
            );
            for (UInt32 i = 0u; i < static_cast<UInt32>(meshlet.triangleCount) * 3u; ++i)
            {
                ASSERT_LT(mesh.meshletTriangles[meshlet.triangleOffset + i], meshlet.vertexCount);
            }
            for (UInt32 v = 0u; v < meshlet.vertexCount; ++v)
            {
                const UInt32 local = mesh.meshletVertices[meshlet.vertexOffset + v];
                ASSERT_LT(local, lod.vertexCount);
                const Vec3 offset = mesh.positions[lod.firstVertex + local] - bounds.center;
                EXPECT_LE(offset.length(), bounds.radius * 1.001f + 1e-5f);
            }
            triangleTotal += meshlet.triangleCount;
        }
        EXPECT_EQ(triangleTotal * 3u, lod.indexCount);
    }
}

}   // namespace

TEST(MeshCookerTest, CubeWeldsCornersAndGeneratesFlatFrames)
{
    CookedMesh cooked{};
    cookAndValidate(makeCube(false), MeshCookSettings{}, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    // 36 corners → 4 unique (position, flat normal, UV) per face.
    ASSERT_GE(cooked.lods.size(), 1u);
    EXPECT_EQ(cooked.lods[0].vertexCount, 24u);
    EXPECT_EQ(cooked.lods[0].indexCount, 36u);
    EXPECT_EQ(cooked.lods[0].geometricError, 0.0f);
    EXPECT_EQ(cooked.header.indexFormat, rendercore::IndexFormat::UInt16);
    EXPECT_EQ(cooked.header.streams, rendercore::VertexStreamMask::Required);

    gp::ConstVectorView<rendercore::VertexTangentFrame> frames{};
    asset::AssetBlobView blobView{};
    ASSERT_EQ(asset::validateAssetBlob(cooked.blob, asset::AssetType::Mesh, blobView), asset::AssetBlobError::None);
    ASSERT_TRUE(
        asset::viewChunkAs(
            blobView.getRawChunkBytes(
                asset::makeVertexStreamChunk(static_cast<UInt32>(rendercore::VertexStream::TangentFrame))
            ),
            frames
        )
    );
    for (UInt32 v = 0u; v < cooked.lods[0].vertexCount; ++v)
    {
        // Axis-aligned flat normal, tangent orthogonal to it.
        const Vec3 normal = rendercore::unpackNormal(frames[v]);
        const Vec3 tangent = rendercore::unpackTangent(frames[v]);
        EXPECT_NEAR(gp::math::abs(normal.x) + gp::math::abs(normal.y) + gp::math::abs(normal.z), 1.0f, 1e-3f);
        EXPECT_NEAR(normal.dot(tangent), 0.0f, 1e-3f);
    }
    expectMeshletsValid(cooked);
}

TEST(MeshCookerTest, SectionsAreSortedAndNeverShareVertices)
{
    CookedMesh cooked{};
    cookAndValidate(makeCube(true), MeshCookSettings{}, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    const rendercore::MeshLod& lod0 = cooked.lods[0];
    ASSERT_EQ(lod0.sectionCount, 2u);
    EXPECT_EQ(cooked.sections[0].materialSlot, 2u);   // Sorted by slot.
    EXPECT_EQ(cooked.sections[1].materialSlot, 7u);
    EXPECT_EQ(cooked.sections[0].indexCount, 18u);
    EXPECT_EQ(cooked.sections[1].indexCount, 18u);
    EXPECT_EQ(lod0.vertexCount, 24u);
    expectMeshletsValid(cooked);

    // No vertex is referenced by both sections.
    gp::Vector<UInt8> owner{};
    owner.resize(lod0.vertexCount, 0u);
    for (UInt32 s = 0u; s < 2u; ++s)
    {
        const rendercore::MeshSection& section = cooked.sections[s];
        for (UInt32 i = 0u; i < section.indexCount; ++i)
        {
            UInt8& tag = owner[cooked.indices[section.firstIndex + i]];
            EXPECT_TRUE(tag == 0u || tag == s + 1u);
            tag = static_cast<UInt8>(s + 1u);
        }
    }
}

TEST(MeshCookerTest, IcosphereLodChainHasMonotonicErrorAndShrinks)
{
    const MeshDescription source = makeIcosphere(3u);
    CookedMesh cooked{};
    cookAndValidate(source, MeshCookSettings{}, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    // 1280 triangles; subdivision emitted every shared midpoint twice, welding merges them back to 642.
    EXPECT_GT(source.positions.size(), 642u);
    EXPECT_EQ(cooked.lods[0].vertexCount, 642u);
    EXPECT_EQ(cooked.lods[0].indexCount, 1280u * 3u);

    ASSERT_GE(cooked.lods.size(), 2u);
    for (USize i = 1u; i < cooked.lods.size(); ++i)
    {
        EXPECT_LT(cooked.lods[i].indexCount, cooked.lods[i - 1u].indexCount);
        EXPECT_GE(cooked.lods[i].geometricError, cooked.lods[i - 1u].geometricError);
        EXPECT_GT(cooked.lods[i].geometricError, 0.0f);
        EXPECT_EQ(cooked.lods[i].firstVertex, cooked.lods[i - 1u].firstVertex + cooked.lods[i - 1u].vertexCount);
    }
    expectMeshletsValid(cooked);
    EXPECT_GT(cooked.lods[0].meshletCount, 1u);
}

TEST(MeshCookerTest, BoundsContainEveryVertex)
{
    CookedMesh cooked{};
    cookAndValidate(makeIcosphere(2u), MeshCookSettings{}, cooked);
    if (HasFatalFailure())
    {
        return;
    }

    const rendercore::MeshBounds& bounds = cooked.header.bounds;
    EXPECT_NEAR(bounds.sphereRadius, 1.0f, 1e-3f);
    const math::Aabb box = bounds.toAabb();
    for (const Vec3& position: cooked.positions)
    {
        EXPECT_LE(position.x, box.max.x + 1e-5f);
        EXPECT_GE(position.x, box.min.x - 1e-5f);
        EXPECT_LE(position.y, box.max.y + 1e-5f);
        EXPECT_GE(position.y, box.min.y - 1e-5f);
        EXPECT_LE(position.z, box.max.z + 1e-5f);
        EXPECT_GE(position.z, box.min.z - 1e-5f);
        EXPECT_LE((position - bounds.center).length(), bounds.sphereRadius + 1e-5f);
    }
}

TEST(MeshCookerTest, MalformedDescriptionsAreRejected)
{
    AssetBlobWriter writer(asset::AssetType::Mesh, 1u, 0u, kMeshCookerVersion);

    MeshDescription empty{};
    EXPECT_FALSE(cookMesh(empty, MeshCookSettings{}, writer));

    MeshDescription outOfRange = makeCube(false);
    outOfRange.indices[4] = 999u;
    EXPECT_FALSE(cookMesh(outOfRange, MeshCookSettings{}, writer));

    MeshDescription partialTriangle = makeCube(false);
    partialTriangle.indices.pushBack(0u);
    EXPECT_FALSE(cookMesh(partialTriangle, MeshCookSettings{}, writer));

    MeshDescription mismatchedUVs = makeCube(false);
    mismatchedUVs.uv0.pushBack(Vec2(0.0f));
    EXPECT_FALSE(cookMesh(mismatchedUVs, MeshCookSettings{}, writer));
}

// The cull shaders skip the normal-cone test for this flag: without it, double-sided cloth loses its back faces.
TEST(MeshCookerTest, DoubleSidedSlotsFlagTheirMeshlets)
{
    MeshDescription source = makeCube(true);
    source.doubleSidedSlots.pushBack(7u);
    CookedMesh cooked{};
    cookAndValidate(source, MeshCookSettings{}, cooked);
    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(cooked.blob, asset::AssetType::Mesh, view), asset::AssetBlobError::None);
    ClusterDagData dag{};
    ASSERT_TRUE(deserializeClusterDag(view.getRawChunkBytes(asset::ChunkType::ClusterDag), dag));

    const auto check = [](const rendercore::Meshlet& meshlet) -> void
    {
        const bool isFlagged =
            (meshlet.flags & rendercore::MeshletFlags::DoubleSided) != rendercore::MeshletFlags::None;
        EXPECT_EQ(isFlagged, meshlet.materialSlot == 7u);
    };
    ASSERT_FALSE(cooked.meshlets.isEmpty());
    ASSERT_FALSE(dag.clusters.isEmpty());
    for (const rendercore::Meshlet& meshlet: cooked.meshlets)
    {
        check(meshlet);
    }
    for (const rendercore::Meshlet& cluster: dag.clusters)
    {
        check(cluster);
    }
}

TEST(MeshCookerTest, ZeroNormalsAndTangentsAreGeneratedPerVertex)
{
    MeshDescription source = makeCube(false);
    for (USize i = 0u; i < source.positions.size(); ++i)
    {
        // Only the -z face has a frame of its own, with a tangent its UVs would not give.
        const Float32 isAuthored = i < 6u ? 1.0f : 0.0f;
        source.normals.pushBack(Vec3(0.0f, 0.0f, -isAuthored));
        source.tangents.pushBack(math::Vector4<Float32>(isAuthored * 0.6f, isAuthored * 0.8f, 0.0f, isAuthored));
    }
    CookedMesh cooked{};
    cookAndValidate(source, MeshCookSettings{}, cooked);
    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(cooked.blob, asset::AssetType::Mesh, view), asset::AssetBlobError::None);
    gp::ConstVectorView<rendercore::VertexTangentFrame> frames{};
    const UInt32 stream = static_cast<UInt32>(rendercore::VertexStream::TangentFrame);
    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::makeVertexStreamChunk(stream)), frames));

    UInt32 verticesPerSide[6]{};
    UInt32 authoredTangents = 0u;
    for (UInt32 v = 0u; v < cooked.lods[0].vertexCount; ++v)
    {
        const Vec3 normal = rendercore::unpackNormal(frames[v]);
        const Vec3 tangent = rendercore::unpackTangent(frames[v]);
        for (UInt32 side = 0u; side < 6u; ++side)
        {
            const Float32 facing = normal[static_cast<Int32>(side / 2u)] * (side % 2u == 0u ? 1.0f : -1.0f);
            verticesPerSide[side] += facing > 0.99f ? 1u : 0u;
        }
        const bool isAuthored = tangent.dot(Vec3(0.6f, 0.8f, 0.0f)) > 0.999f;
        authoredTangents += isAuthored ? 1u : 0u;
        EXPECT_NEAR(normal.dot(tangent), 0.0f, 1e-3f);
    }
    for (const UInt32 count: verticesPerSide)
    {
        EXPECT_EQ(count, 4u);
    }
    EXPECT_EQ(authoredTangents, 4u);
}

TEST(MeshCookerTest, CookMeshEmitsValidClusterDagChunkWithMonotonicErrors)
{
    EXPECT_EQ(kMeshCookerVersion, 12u);

    const MeshDescription meshes[2]{ makeCube(true), makeIcosphere(3u) };
    for (const MeshDescription& source: meshes)
    {
        CookedMesh cooked{};
        cookAndValidate(source, MeshCookSettings{}, cooked);
        if (HasFatalFailure())
        {
            return;
        }

        asset::AssetBlobView blobView{};
        ASSERT_EQ(asset::validateAssetBlob(cooked.blob, asset::AssetType::Mesh, blobView), asset::AssetBlobError::None);

        const gp::ConstVectorView<UInt8> dagBytes = blobView.getRawChunkBytes(asset::ChunkType::ClusterDag);
        ASSERT_FALSE(dagBytes.isEmpty());

        ClusterDagData dag{};
        ASSERT_TRUE(deserializeClusterDag(dagBytes, dag));
        EXPECT_EQ(dag.header.rootNodeIndex, 0u);
        EXPECT_GT(dag.header.nodeCount, 0u);
        EXPECT_GT(dag.header.groupCount, 0u);
        EXPECT_GT(dag.header.clusterCount, 0u);
        ASSERT_LT(dag.header.rootGroupIndex, dag.groups.size());
        EXPECT_EQ(dag.groups[dag.header.rootGroupIndex].parentError, rendercore::kClusterDagInfiniteError);

        for (const rendercore::ClusterGroup& group: dag.groups)
        {
            EXPECT_TRUE(rendercore::isClusterErrorMonotonic(group));
        }

        // Every DAG cluster vertex index must address LOD 0's fetch-reordered GPU vertex stream.
        const rendercore::MeshLod& lod0 = cooked.lods[0];
        for (const UInt32 vertexIdx: dag.clusterVertices)
        {
            EXPECT_LT(vertexIdx, lod0.vertexCount);
        }

        gp::Vector<UInt32> nearCut{};
        selectClusterDagCut(dag, Vec3(0.0f, 0.0f, 1.5f), 1000.0f, 1.0f, nearCut);
        EXPECT_FALSE(nearCut.isEmpty());

        gp::Vector<UInt32> farCut{};
        selectClusterDagCut(dag, Vec3(0.0f, 0.0f, 10000.0f), 1000.0f, 1.0f, farCut);
        EXPECT_FALSE(farCut.isEmpty());
        EXPECT_LE(farCut.size(), nearCut.size());

        // NG-302: verify ChunkType::ClusterPages is emitted with self-contained attributes.
        const gp::ConstVectorView<UInt8> pagesBytes = blobView.getRawChunkBytes(asset::ChunkType::ClusterPages);
        ASSERT_FALSE(pagesBytes.isEmpty());
        ClusterPagesData pages{};
        ASSERT_TRUE(deserializeClusterPages(pagesBytes, pages));
        EXPECT_TRUE(validateClusterPages(pages, dag));
        EXPECT_GE(pages.header.pageCount, 1u);
        EXPECT_EQ(pages.header.rootPageCount, 1u);
        EXPECT_NE(
            pages.pages[0u].header.flags & rendercore::ClusterPageFlags::HasAttributes,
            rendercore::ClusterPageFlags::None
        );
    }
}

TEST(MeshCookerTest, CookMeshConvergesOnUnweldedMultiMaterialDisconnectedQuads)
{
    // Simulates Sponza-like flat-shaded architecture / foliage: 25 material slots, 600 disconnected quads (1200 tris)
    // where 100% of edges are topological borders or material seams.
    MeshDescription desc{};
    constexpr UInt32 kMaterialCount = 25u;
    constexpr UInt32 kQuadsPerMat = 24u;
    for (UInt32 m = 0u; m < kMaterialCount; ++m)
    {
        for (UInt32 q = 0u; q < kQuadsPerMat; ++q)
        {
            const Float32 ox = static_cast<Float32>(m) * 2.0f;
            const Float32 oy = static_cast<Float32>(q) * 2.0f;
            const UInt32 base = static_cast<UInt32>(desc.positions.size());
            desc.positions.pushBack(Vec3(ox, oy, 0.0f));
            desc.positions.pushBack(Vec3(ox + 1.0f, oy, 0.0f));
            desc.positions.pushBack(Vec3(ox + 1.0f, oy + 1.0f, 0.0f));
            desc.positions.pushBack(Vec3(ox, oy + 1.0f, 0.0f));
            desc.uv0.pushBack(Vec2(0.0f, 0.0f));
            desc.uv0.pushBack(Vec2(1.0f, 0.0f));
            desc.uv0.pushBack(Vec2(1.0f, 1.0f));
            desc.uv0.pushBack(Vec2(0.0f, 1.0f));
            const UInt32 quadIdx[6]{ base + 0u, base + 1u, base + 2u, base + 0u, base + 2u, base + 3u };
            desc.indices.append(quadIdx, 6u);
            desc.triangleSections.pushBack(m);
            desc.triangleSections.pushBack(m);
        }
    }

    CookedMesh cooked{};
    cookAndValidate(desc, MeshCookSettings{}, cooked);
    ASSERT_FALSE(HasFatalFailure());

    asset::AssetBlobView blobView{};
    ASSERT_EQ(asset::validateAssetBlob(cooked.blob, asset::AssetType::Mesh, blobView), asset::AssetBlobError::None);

    ClusterDagData dag{};
    ASSERT_TRUE(deserializeClusterDag(blobView.getRawChunkBytes(asset::ChunkType::ClusterDag), dag));
    EXPECT_EQ(dag.header.rootNodeIndex, 0u);
    EXPECT_GT(dag.header.clusterCount, 0u);

    ClusterPagesData pages{};
    ASSERT_TRUE(deserializeClusterPages(blobView.getRawChunkBytes(asset::ChunkType::ClusterPages), pages));
    EXPECT_TRUE(validateClusterPages(pages, dag));
}

TEST(MeshCookerTest, RtFallbackPercentTrianglesSelectsCoarserFallbackLod)
{
    const MeshDescription sphere = makeIcosphere(3u);

    MeshCookSettings fallbackSettings{};
    fallbackSettings.maxLodCount = 4u;
    fallbackSettings.lodIndexRatio = 0.5f;
    fallbackSettings.rtFallbackPercentTriangles = 0.25f;

    CookedMesh cookedFallback{};
    cookAndValidate(sphere, fallbackSettings, cookedFallback);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_GT(cookedFallback.lods.size(), 1u);
    EXPECT_GT(cookedFallback.header.rtFallbackLodIndex, 0u);
    ASSERT_LT(cookedFallback.header.rtFallbackLodIndex, cookedFallback.lods.size());
    EXPECT_LT(
        cookedFallback.lods[cookedFallback.header.rtFallbackLodIndex].indexCount, cookedFallback.lods[0].indexCount
    );

    MeshCookSettings fullSettings = fallbackSettings;
    fullSettings.rtFallbackPercentTriangles = 1.0f;

    CookedMesh cookedFull{};
    cookAndValidate(sphere, fullSettings, cookedFull);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(cookedFull.header.rtFallbackLodIndex, 0u);
}

}   // namespace gp::cooker::tests
