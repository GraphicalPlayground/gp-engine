// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "AssetBlobWriter.hpp"
#include "ClusterDagCooker.hpp"
#include "ClusterPageCooker.hpp"
#include "containers/maps/Map.hpp"
#include "format/AssetBlobValidation.hpp"
#include "geometry/ClusterPageValidation.hpp"
#include "geometry/VertexPacking.hpp"
#include "io/AssetCompression.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Builds a welded closed 2-manifold unit icosphere (`20 * 4^levels` triangles).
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

}   // namespace

TEST(ClusterPagesTest, RejectsInvalidInputsAndOversizedBudget)
{
    ClusterDagData emptyDag{};
    gp::Vector<rendercore::VertexPosition> positions;
    positions.pushBack(Vec3(0.0f, 0.0f, 0.0f));

    ClusterPageCookSettings settings{};
    ClusterPagesData outPages{};
    EXPECT_FALSE(buildClusterPages(
        emptyDag,
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        settings,
        outPages
    ));

    // Budget exceeding hard 128 KiB limit must be rejected.
    ClusterPageCookSettings tooBig{};
    tooBig.maxPageBytes = rendercore::kClusterPageMaxBytes + 1u;
    EXPECT_FALSE(buildClusterPages(
        emptyDag, gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()), tooBig, outPages
    ));

    // Truncated serialized payload must fail deserialization cleanly.
    const UInt8 tiny[8]{};
    EXPECT_FALSE(deserializeClusterPages(gp::ConstVectorView<UInt8>(tiny, sizeof(tiny)), outPages));
}

TEST(ClusterPagesTest, PacksIcosphereDagWithin128KiBWithSelfContainedRootPageAndValidFixups)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(4u, positions, indices);   // 5,120 triangles.

    ClusterDagData dag{};
    ClusterDagCookSettings dagSettings{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        dagSettings,
        dag
    ));

    // 1. Pack with default 128 KiB page budget.
    {
        ClusterPageCookSettings pageSettings{};
        ClusterPagesData pages{};
        ASSERT_TRUE(buildClusterPages(
            dag,
            gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
            pageSettings,
            pages
        ));
        EXPECT_TRUE(validateClusterPages(pages, dag));
        for (USize p = 0u; p < pages.pages.size(); ++p)
        {
            EXPECT_LE(pages.pages[p].header.payloadBytes, rendercore::kClusterPageMaxBytes);
            EXPECT_EQ(pages.pages[p].bytes.size(), pages.pages[p].header.payloadBytes);
        }
    }

    // 2. Pack with tight 8 KiB page budget to exercise multi-page root + streaming split and parent-page fixups.
    ClusterPageCookSettings multiPageSettings{};
    multiPageSettings.maxPageBytes = 8u * 1024u;
    ClusterPagesData pages{};
    ASSERT_TRUE(buildClusterPages(
        dag,
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        multiPageSettings,
        pages
    ));
    EXPECT_TRUE(validateClusterPages(pages, dag));
    EXPECT_GT(pages.header.pageCount, 3u);
    EXPECT_EQ(pages.header.rootPageCount, 1u);

    // Every page strictly <= configured budget <= 128 KiB; Page 0 = RootPage, Pages 1..N-1 = StreamingPage.
    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        EXPECT_LE(pages.directory[p].rawSize, multiPageSettings.maxPageBytes);
        EXPECT_LE(pages.directory[p].rawSize, rendercore::kClusterPageMaxBytes);
        EXPECT_LE(pages.directory[p].storedSize, pages.directory[p].rawSize);
        if (p == 0u)
        {
            EXPECT_NE(
                pages.directory[p].flags & rendercore::ClusterPageFlags::RootPage, rendercore::ClusterPageFlags::None
            );
        }
        else
        {
            EXPECT_NE(
                pages.directory[p].flags & rendercore::ClusterPageFlags::StreamingPage,
                rendercore::ClusterPageFlags::None
            );
        }
    }

    // Verify Page 0 (root page) is 100% self-contained: decode every root cluster vertex & triangle directly from
    // `pages.pages[0].bytes` without touching external vertex streams, and verify quantized positions match source.
    const ClusterPageBlob& rootPage = pages.pages[0u];
    const rendercore::ClusterPageHeader& rootHdr = rootPage.header;
    const rendercore::ClusterGroup& rootGroup = dag.groups[dag.header.rootGroupIndex];
    ASSERT_EQ(rootGroup.clusterCount, 1u);
    const UInt32 rootClusterIdx = rootGroup.firstCluster;
    const rendercore::ClusterPageFixupEntry& rootFixup = pages.fixups[rootClusterIdx];
    EXPECT_EQ(rootFixup.pageIndex, rendercore::kClusterPageRootIndex);
    EXPECT_EQ(rootFixup.parentPageIndex, rendercore::kClusterPageInvalidIndex);

    rendercore::Meshlet rootMeshlet{};
    gp::memory::copyMemory(
        &rootMeshlet,
        rootPage.bytes.data() + rootHdr.clusterTableOffset + rootFixup.localClusterIndex * sizeof(rendercore::Meshlet),
        sizeof(rootMeshlet)
    );
    rendercore::ClusterPositionQuantization rootQuant{};
    gp::memory::copyMemory(
        &rootQuant,
        rootPage.bytes.data() + rootHdr.quantTableOffset +
            rootFixup.localClusterIndex * sizeof(rendercore::ClusterPositionQuantization),
        sizeof(rootQuant)
    );
    EXPECT_EQ(rootMeshlet.vertexCount, dag.clusters[rootClusterIdx].vertexCount);
    EXPECT_EQ(rootMeshlet.triangleCount, dag.clusters[rootClusterIdx].triangleCount);

    // Every local triangle index in the root cluster must be in bounds `[0, rootMeshlet.vertexCount)` and every
    // quantized vertex must decode within 1 quantization step of the original mesh-local vertex position.
    for (UInt32 v = 0u; v < rootMeshlet.vertexCount; ++v)
    {
        rendercore::QuantizedClusterPosition qpos{};
        gp::memory::copyMemory(
            &qpos,
            rootPage.bytes.data() + rootHdr.positionStreamOffset +
                (rootMeshlet.vertexOffset + v) * sizeof(rendercore::QuantizedClusterPosition),
            sizeof(qpos)
        );
        const Vec3 decoded = rendercore::unpackClusterPosition(qpos, rootQuant);
        const rendercore::VertexPosition& expected =
            positions[dag.clusterVertices[dag.clusters[rootClusterIdx].vertexOffset + v]];
        const Float32 tol = rootQuant.stepSize * 1.01f + 1e-5f;
        EXPECT_NEAR(decoded.x, expected.x, tol);
        EXPECT_NEAR(decoded.y, expected.y, tol);
        EXPECT_NEAR(decoded.z, expected.z, tol);
    }
    const UInt8* const rootTriBase = rootPage.bytes.data() + rootHdr.triangleStreamOffset + rootMeshlet.triangleOffset;
    for (UInt32 t = 0u; t < static_cast<UInt32>(rootMeshlet.triangleCount) * 3u; ++t)
    {
        EXPECT_LT(rootTriBase[t], rootMeshlet.vertexCount);
    }

    // Verify fixup table: non-root clusters have valid parentPageIndex < pageCount.
    UInt32 nonRootWithParent = 0u;
    for (UInt32 c = 0u; c < pages.header.clusterCount; ++c)
    {
        if (c != rootClusterIdx && pages.fixups[c].parentPageIndex != rendercore::kClusterPageInvalidIndex)
        {
            EXPECT_LT(pages.fixups[c].parentPageIndex, pages.header.pageCount);
            ++nonRootWithParent;
        }
    }
    EXPECT_GT(nonRootWithParent, 0u);
}

TEST(ClusterPagesTest, RejectsGroupWhoseClustersAreNotOnAscendingContiguousPages)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(4u, positions, indices);

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        ClusterDagCookSettings{},
        dag
    ));
    ClusterPageCookSettings pageSettings{};
    pageSettings.maxPageBytes = 8u * 1024u;
    ClusterPagesData pages{};
    ASSERT_TRUE(buildClusterPages(
        dag, gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()), pageSettings, pages
    ));
    ASSERT_TRUE(validateClusterPages(pages, dag));

    // Swap the second cluster slot of a multi-cluster group with a cluster two or more pages away: the mapping stays
    // 1-to-1, but the group's pages now jump.
    const rendercore::ClusterGroup& rootGroup = dag.groups[dag.header.rootGroupIndex];
    bool swapped = false;
    for (UInt32 g = 0u; g < static_cast<UInt32>(dag.groups.size()) && !swapped; ++g)
    {
        const rendercore::ClusterGroup& group = dag.groups[g];
        if (g == dag.header.rootGroupIndex || group.clusterCount < 2u)
        {
            continue;
        }
        const UInt32 victim = group.firstCluster + 1u;
        const UInt32 page = pages.fixups[victim].pageIndex;
        for (UInt32 c = 0u; c < pages.header.clusterCount; ++c)
        {
            const bool isRootCluster =
                c >= rootGroup.firstCluster && c < rootGroup.firstCluster + rootGroup.clusterCount;
            const UInt32 other = pages.fixups[c].pageIndex;
            if (!isRootCluster && (other > page + 1u || other + 1u < page))
            {
                const rendercore::ClusterPageFixupEntry tmp = pages.fixups[victim];
                pages.fixups[victim] = pages.fixups[c];
                pages.fixups[c] = tmp;
                swapped = true;
                break;
            }
        }
    }
    ASSERT_TRUE(swapped);
    EXPECT_FALSE(validateClusterPages(pages, dag));
}

TEST(ClusterPagesTest, SerializesAndRoundTripsThroughGpmsClusterPagesChunk)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(3u, positions, indices);   // 1,280 triangles.

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        ClusterDagCookSettings{},
        dag
    ));

    ClusterPageCookSettings pageSettings{};
    pageSettings.maxPageBytes = 4u * 1024u;
    ClusterPagesData pages{};
    ASSERT_TRUE(buildClusterPages(
        dag, gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()), pageSettings, pages
    ));
    ASSERT_GT(pages.header.pageCount, 2u);

    // Pack both `ClusterDag` and `ClusterPages` chunks into a `GPMS` (`AssetType::Mesh`) blob.
    AssetBlobWriter writer(asset::AssetType::Mesh, 1201u, 0x1201u, 1u);
    ASSERT_TRUE(writeClusterDagChunk(dag, writer));
    ASSERT_TRUE(writeClusterPagesChunk(pages, writer));

    const gp::Vector<UInt8> blobBytes = writer.finish();
    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(blobBytes, asset::AssetType::Mesh, view), asset::AssetBlobError::None);

    const gp::ConstVectorView<UInt8> chunkView = view.getRawChunkBytes(asset::ChunkType::ClusterPages);
    ASSERT_FALSE(chunkView.isEmpty());

    ClusterPagesData decoded{};
    ASSERT_TRUE(deserializeClusterPages(chunkView, decoded));
    EXPECT_TRUE(validateClusterPages(decoded, dag));
    EXPECT_EQ(decoded.header.pageCount, pages.header.pageCount);
    EXPECT_EQ(decoded.header.clusterCount, pages.header.clusterCount);
    EXPECT_EQ(decoded.fixups.size(), pages.fixups.size());
    EXPECT_EQ(
        gp::memory::compareMemory(
            decoded.fixups.data(), pages.fixups.data(), pages.fixups.size() * sizeof(rendercore::ClusterPageFixupEntry)
        ),
        0
    );
    ASSERT_EQ(decoded.dependencyRanges.size(), pages.dependencyRanges.size());
    ASSERT_EQ(decoded.dependencyPages.size(), pages.dependencyPages.size());
    EXPECT_EQ(
        gp::memory::compareMemory(
            decoded.dependencyRanges.data(),
            pages.dependencyRanges.data(),
            pages.dependencyRanges.size() * sizeof(rendercore::ClusterPageDependencyRange)
        ),
        0
    );
    EXPECT_EQ(
        gp::memory::compareMemory(
            decoded.dependencyPages.data(), pages.dependencyPages.data(), pages.dependencyPages.size() * sizeof(UInt32)
        ),
        0
    );

    // Verify ranged read + per-page decode of every page matches its cooked payload byte-for-byte.
    for (UInt32 p = 0u; p < decoded.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDirectoryEntry& dir = decoded.directory[p];
        const gp::ConstVectorView<UInt8> storedSlice =
            chunkView.slice(static_cast<USize>(decoded.header.pagesByteOffset) + dir.storedOffset, dir.storedSize);
        ASSERT_EQ(dir.rawSize, pages.pages[p].bytes.size());

        const bool isCompressed =
            (dir.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None;
        if (isCompressed)
        {
            gp::Vector<UInt8> pageDecoded{};
            ASSERT_TRUE(asset::decompressZstd(storedSlice, dir.rawSize, pageDecoded));
            ASSERT_EQ(pageDecoded.size(), dir.rawSize);
            EXPECT_EQ(gp::memory::compareMemory(pageDecoded.data(), pages.pages[p].bytes.data(), dir.rawSize), 0);
        }
        else
        {
            EXPECT_EQ(dir.storedSize, dir.rawSize);
            EXPECT_EQ(gp::memory::compareMemory(storedSlice.data(), pages.pages[p].bytes.data(), dir.rawSize), 0);
        }
    }
}

TEST(ClusterPagesTest, CookedChunkPassesTheRuntimeTrustBoundaryAndCorruptionIsRejected)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(3u, positions, indices);

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        ClusterDagCookSettings{},
        dag
    ));
    ClusterPageCookSettings pageSettings{};
    pageSettings.maxPageBytes = 4u * 1024u;
    ClusterPagesData pages{};
    ASSERT_TRUE(buildClusterPages(
        dag, gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()), pageSettings, pages
    ));
    AssetBlobWriter writer(asset::AssetType::Mesh, 1202u, 0x1202u, 1u);
    ASSERT_TRUE(writeClusterPagesChunk(pages, writer));
    const gp::Vector<UInt8> blobBytes = writer.finish();
    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(blobBytes, asset::AssetType::Mesh, view), asset::AssetBlobError::None);
    const gp::ConstVectorView<UInt8> chunkView = view.getRawChunkBytes(asset::ChunkType::ClusterPages);
    ClusterPagesData decoded{};
    ASSERT_TRUE(deserializeClusterPages(chunkView, decoded));
    const gp::ConstVectorView<rendercore::ClusterPageDirectoryEntry> directory(
        decoded.directory.data(), decoded.directory.size()
    );
    const gp::ConstVectorView<rendercore::ClusterPageFixupEntry> fixups(decoded.fixups.data(), decoded.fixups.size());

    // What the cooker writes is what the runtime accepts: tables and every decoded page payload.
    EXPECT_TRUE(rendercore::isValidClusterPageTables(decoded.header, directory, fixups, chunkView.size()));
    for (UInt32 p = 0u; p < decoded.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDirectoryEntry& dir = decoded.directory[p];
        EXPECT_TRUE(
            rendercore::isValidClusterPage(
                dir, gp::ConstVectorView<UInt8>(decoded.pages[p].bytes.data(), decoded.pages[p].bytes.size())
            )
        ) << "page "
          << p;
    }

    // A truncated chunk cuts the last page short.
    EXPECT_FALSE(rendercore::isValidClusterPageTables(decoded.header, directory, fixups, chunkView.size() - 1u));

    // A local triangle index past its cluster's vertices makes the page invalid.
    const UInt32 lastPage = decoded.header.pageCount - 1u;
    gp::Vector<UInt8> corruptPage = pages.pages[lastPage].bytes;
    rendercore::ClusterPageHeader pageHeader{};
    gp::memory::copyMemory(&pageHeader, corruptPage.data(), sizeof(pageHeader));
    corruptPage[pageHeader.triangleStreamOffset] = 0xFFu;
    EXPECT_FALSE(
        rendercore::isValidClusterPage(
            decoded.directory[lastPage], gp::ConstVectorView<UInt8>(corruptPage.data(), corruptPage.size())
        )
    );
}

TEST(ClusterPagesTest, DependencyListsHoldEveryParentPageAndEverySiblingPartPage)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(3u, positions, indices);   // 1,280 triangles.

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        ClusterDagCookSettings{},
        dag
    ));

    // A tiny budget splits groups across pages, so both parent and part runs are exercised.
    ClusterPageCookSettings pageSettings{};
    pageSettings.maxPageBytes = 2u * 1024u;
    ClusterPagesData pages{};
    ASSERT_TRUE(buildClusterPages(
        dag, gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()), pageSettings, pages
    ));
    ASSERT_TRUE(validateClusterPageDependencies(pages));
    ASSERT_EQ(pages.dependencyRanges.size(), pages.header.pageCount);
    EXPECT_EQ(pages.dependencyRanges[0u].parentCount, 0u);

    const auto contains = [&pages](const UInt32 page, const UInt32 target, const bool parents) -> bool
    {
        const rendercore::ClusterPageDependencyRange& range = pages.dependencyRanges[page];
        const UInt32 first = range.firstDependency + (parents ? 0u : range.parentCount);
        const UInt32 count = parents ? range.parentCount : range.partCount;
        for (UInt32 i = 0u; i < count; ++i)
        {
            if (pages.dependencyPages[first + i] == target)
            {
                return true;
            }
        }
        return false;
    };

    // Every (child page -> parent cluster page) edge and every (page <-> page sharing a group) edge is listed.
    UInt32 partEdges = 0u;
    for (UInt32 c = 0u; c < pages.header.clusterCount; ++c)
    {
        const UInt32 parentPage = pages.fixups[c].pageIndex;
        const UInt32 childGroup = dag.clusterSourceGroups[c];
        if (childGroup < dag.groups.size())
        {
            const rendercore::ClusterGroup& grp = dag.groups[childGroup];
            for (UInt32 i = 0u; i < grp.clusterCount; ++i)
            {
                const UInt32 childPage = pages.fixups[grp.firstCluster + i].pageIndex;
                if (childPage != parentPage)
                {
                    EXPECT_TRUE(contains(childPage, parentPage, true)) << "child page " << childPage;
                }
            }
        }
        const rendercore::ClusterGroup& ownGroup = dag.groups[pages.fixups[c].groupIndex];
        for (UInt32 i = 0u; i < ownGroup.clusterCount; ++i)
        {
            const UInt32 siblingPage = pages.fixups[ownGroup.firstCluster + i].pageIndex;
            if (siblingPage != parentPage)
            {
                EXPECT_TRUE(contains(parentPage, siblingPage, false)) << "page " << parentPage;
                ++partEdges;
            }
        }
    }
    EXPECT_GT(partEdges, 0u);

    // A corrupt parent edge pointing at a finer page (a cycle risk) is rejected.
    ClusterPagesData corrupt = pages;
    const UInt32 lastPage = corrupt.header.pageCount - 1u;
    rendercore::ClusterPageDependencyRange& lastRange = corrupt.dependencyRanges[lastPage];
    if (lastRange.parentCount > 0u)
    {
        corrupt.dependencyPages[lastRange.firstDependency] = lastPage;
        EXPECT_FALSE(validateClusterPageDependencies(corrupt));
    }
}

TEST(ClusterPagesTest, PacksFullAttributesAndRoundTripsTangentFrameAndUV0)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(3u, positions, indices);   // 1,280 triangles.

    const rendercore::UVScaleBias uvScaleBias =
        rendercore::computeUVScaleBias(math::Vector2<Float32>(0.0f, 0.0f), math::Vector2<Float32>(2.0f, 3.0f));
    gp::Vector<rendercore::VertexTangentFrame> tangentFrames;
    gp::Vector<rendercore::VertexUV> uv0;
    tangentFrames.reserve(positions.size());
    uv0.reserve(positions.size());
    for (USize i = 0u; i < positions.size(); ++i)
    {
        const Vec3 n = positions[i].getSafeNormal();
        const Vec3 up = (gp::math::abs(n.y) < 0.9f) ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
        const Vec3 t = up.cross(n).getSafeNormal();
        tangentFrames.pushBack(rendercore::packTangentFrame(n, t, 1.0f));
        const Float32 u = (n.x * 0.5f + 0.5f) * 2.0f;
        const Float32 v = (n.y * 0.5f + 0.5f) * 3.0f;
        uv0.pushBack(rendercore::packUV(math::Vector2<Float32>(u, v), uvScaleBias));
    }

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        ClusterDagCookSettings{},
        dag
    ));

    gp::Vector<rendercore::UVScaleBias> clusterUvScaleBias;
    clusterUvScaleBias.resize(dag.clusters.size(), uvScaleBias);

    ClusterPageAttributeStreams attrStreams{};
    attrStreams.tangentFrames =
        gp::ConstVectorView<rendercore::VertexTangentFrame>(tangentFrames.data(), tangentFrames.size());
    attrStreams.uv0 = gp::ConstVectorView<rendercore::VertexUV>(uv0.data(), uv0.size());
    attrStreams.clusterUvScaleBias =
        gp::ConstVectorView<rendercore::UVScaleBias>(clusterUvScaleBias.data(), clusterUvScaleBias.size());

    ClusterPageCookSettings settings{};
    settings.maxPageBytes = 8u * 1024u;
    ClusterPagesData pages{};
    ASSERT_TRUE(buildClusterPages(
        dag,
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        attrStreams,
        settings,
        pages
    ));
    ASSERT_TRUE(validateClusterPages(pages, dag));
    EXPECT_GT(pages.header.pageCount, 1u);

    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        const rendercore::ClusterPageHeader& hdr = pages.pages[p].header;
        EXPECT_LE(hdr.payloadBytes, settings.maxPageBytes);
        EXPECT_NE(hdr.flags & rendercore::ClusterPageFlags::HasAttributes, rendercore::ClusterPageFlags::None);
        EXPECT_GT(hdr.uvScaleBiasTableOffset, 0u);
        EXPECT_GT(hdr.tangentStreamOffset, 0u);
        EXPECT_GT(hdr.uv0StreamOffset, 0u);
    }

    // Verify root cluster attributes decode identically to source vertex streams.
    const UInt32 rootClusterIdx = dag.groups[dag.header.rootGroupIndex].firstCluster;
    const rendercore::ClusterPageFixupEntry& rootFixup = pages.fixups[rootClusterIdx];
    const ClusterPageBlob& rootPage = pages.pages[rootFixup.pageIndex];
    const rendercore::ClusterPageHeader& rootHdr = rootPage.header;

    rendercore::Meshlet rootMeshlet{};
    gp::memory::copyMemory(
        &rootMeshlet,
        rootPage.bytes.data() + rootHdr.clusterTableOffset + rootFixup.localClusterIndex * sizeof(rendercore::Meshlet),
        sizeof(rootMeshlet)
    );
    rendercore::UVScaleBias decodedUvSb{};
    gp::memory::copyMemory(
        &decodedUvSb,
        rootPage.bytes.data() + rootHdr.uvScaleBiasTableOffset +
            rootFixup.localClusterIndex * sizeof(rendercore::UVScaleBias),
        sizeof(decodedUvSb)
    );
    EXPECT_FLOAT_EQ(decodedUvSb.scaleU, uvScaleBias.scaleU);
    EXPECT_FLOAT_EQ(decodedUvSb.scaleV, uvScaleBias.scaleV);
    EXPECT_FLOAT_EQ(decodedUvSb.biasU, uvScaleBias.biasU);
    EXPECT_FLOAT_EQ(decodedUvSb.biasV, uvScaleBias.biasV);

    for (UInt32 v = 0u; v < rootMeshlet.vertexCount; ++v)
    {
        const UInt32 srcVert = dag.clusterVertices[dag.clusters[rootClusterIdx].vertexOffset + v];
        rendercore::VertexTangentFrame pageTf{};
        gp::memory::copyMemory(
            &pageTf,
            rootPage.bytes.data() + rootHdr.tangentStreamOffset +
                (rootMeshlet.vertexOffset + v) * sizeof(rendercore::VertexTangentFrame),
            sizeof(pageTf)
        );
        rendercore::VertexUV pageUv{};
        gp::memory::copyMemory(
            &pageUv,
            rootPage.bytes.data() + rootHdr.uv0StreamOffset +
                (rootMeshlet.vertexOffset + v) * sizeof(rendercore::VertexUV),
            sizeof(pageUv)
        );
        EXPECT_EQ(gp::memory::compareMemory(&pageTf, &tangentFrames[srcVert], sizeof(pageTf)), 0);
        EXPECT_EQ(gp::memory::compareMemory(&pageUv, &uv0[srcVert], sizeof(pageUv)), 0);
    }
}

TEST(ClusterPagesTest, PerPageZstdCompressionShrinksChunkAndEachPageDecodesIndependently)
{
    gp::Vector<rendercore::VertexPosition> positions;
    gp::Vector<UInt32> indices;
    makeWeldedIcosphere(4u, positions, indices);   // 5,120 triangles -> multiple streaming pages.

    ClusterDagData dag{};
    ASSERT_TRUE(buildClusterDag(
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        gp::ConstVectorView<UInt32>{},
        ClusterDagCookSettings{},
        dag
    ));

    ClusterPageCookSettings compressedSettings{};
    compressedSettings.maxPageBytes = 16u * 1024u;
    compressedSettings.compressPages = true;
    ClusterPagesData compressedPages{};
    ASSERT_TRUE(buildClusterPages(
        dag,
        gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()),
        compressedSettings,
        compressedPages
    ));
    ASSERT_GT(compressedPages.header.pageCount, 2u);

    ClusterPageCookSettings rawSettings{};
    rawSettings.maxPageBytes = 16u * 1024u;
    rawSettings.compressPages = false;
    ClusterPagesData rawPages{};
    ASSERT_TRUE(buildClusterPages(
        dag, gp::ConstVectorView<rendercore::VertexPosition>(positions.data(), positions.size()), rawSettings, rawPages
    ));

    gp::Vector<UInt8> compressedChunk{};
    gp::Vector<UInt8> rawChunk{};
    ASSERT_TRUE(serializeClusterPages(compressedPages, compressedChunk));
    ASSERT_TRUE(serializeClusterPages(rawPages, rawChunk));
    EXPECT_LT(compressedChunk.size(), rawChunk.size());

    UInt32 compressedPageCount = 0u;
    for (UInt32 p = 0u; p < compressedPages.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDirectoryEntry& dir = compressedPages.directory[p];
        const rendercore::ClusterPageDirectoryEntry& rawDir = rawPages.directory[p];
        EXPECT_EQ(dir.rawSize, rawDir.rawSize);
        EXPECT_EQ(rawDir.storedSize, rawDir.rawSize);
        EXPECT_EQ(rawDir.flags & rendercore::ClusterPageFlags::CompressedZstd, rendercore::ClusterPageFlags::None);

        const gp::ConstVectorView<UInt8> storedSlice(
            compressedChunk.data() + compressedPages.header.pagesByteOffset + dir.storedOffset, dir.storedSize
        );
        if ((dir.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None)
        {
            ++compressedPageCount;
            EXPECT_LT(dir.storedSize, dir.rawSize);

            gp::Vector<UInt8> decoded{};
            ASSERT_TRUE(asset::decompressZstd(storedSlice, dir.rawSize, decoded));
            ASSERT_EQ(decoded.size(), rawPages.pages[p].bytes.size());
            EXPECT_EQ(gp::memory::compareMemory(decoded.data(), rawPages.pages[p].bytes.data(), dir.rawSize), 0);
        }
    }
    EXPECT_GT(compressedPageCount, 0u);
}

}   // namespace gp::cooker::tests
