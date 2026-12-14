// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/ClusterPageValidation.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

namespace
{

/// @brief One valid self-contained page: one cluster of 3 vertices and 1 triangle, plus its directory entry.
/// @details Section offsets are derived from the layout sizes, so the fixture follows `ClusterPage.hpp` if it changes.
struct OneClusterPage
{
    ClusterPageHeader header{};
    Meshlet cluster{};
    UInt8 triangle[3]{ 0u, 1u, 2u };
    ClusterPageDirectoryEntry entry{};

    OneClusterPage() noexcept
    {
        header.clusterCount = 1u;
        header.vertexCount = 3u;
        header.triangleBytes = kMeshletTriangleAlignment;
        header.clusterTableOffset = sizeof(ClusterPageHeader);
        header.boundsTableOffset = header.clusterTableOffset + sizeof(Meshlet);
        header.quantTableOffset = header.boundsTableOffset + sizeof(MeshletBounds);
        header.positionStreamOffset = header.quantTableOffset + sizeof(ClusterPositionQuantization);
        header.triangleStreamOffset = alignClusterPageOffset(
            header.positionStreamOffset + 3u * sizeof(QuantizedClusterPosition), kClusterPageSectionAlignment
        );
        header.payloadBytes =
            alignClusterPageOffset(header.triangleStreamOffset + header.triangleBytes, kClusterPageSectionAlignment);

        cluster.vertexCount = 3u;
        cluster.triangleCount = 1u;

        entry.storedSize = header.payloadBytes;
        entry.rawSize = header.payloadBytes;
        entry.clusterCount = 1u;
    }

    /// @brief Serializes the page as the cooker would.
    /// @return Exactly `header.payloadBytes` bytes.
    [[nodiscard]] gp::Vector<UInt8> serialize() const noexcept
    {
        gp::Vector<UInt8> bytes{};
        bytes.resize(header.payloadBytes, 0u);
        gp::memory::copyMemory(bytes.data(), &header, sizeof(header));
        gp::memory::copyMemory(bytes.data() + header.clusterTableOffset, &cluster, sizeof(cluster));
        gp::memory::copyMemory(bytes.data() + header.triangleStreamOffset, triangle, sizeof(triangle));
        return bytes;
    }

    /// @brief Serializes and validates against `entry`.
    /// @return Result of `isValidClusterPage`.
    [[nodiscard]] bool isValid() const noexcept
    {
        const gp::Vector<UInt8> bytes = serialize();
        return isValidClusterPage(entry, gp::ConstVectorView<UInt8>(bytes.data(), bytes.size()));
    }
};

/// @brief Tables of a two-page, three-cluster, two-group chunk whose page payloads end exactly at the chunk end.
struct TwoPageTables
{
    ClusterPagesChunkHeader header{};
    ClusterPageDirectoryEntry directory[2]{};
    ClusterPageFixupEntry fixups[3]{};
    USize chunkByteSize{ 0u };

    TwoPageTables() noexcept
    {
        header.pageCount = 2u;
        header.rootPageCount = 1u;
        header.clusterCount = 3u;
        header.groupCount = 2u;
        header.pagesByteOffset = 256u;

        directory[0].storedOffset = 0u;
        directory[0].storedSize = 1024u;
        directory[0].rawSize = 1024u;
        directory[0].clusterCount = 1u;
        directory[1].storedOffset = 1024u;
        directory[1].storedSize = 2048u;
        directory[1].rawSize = 2048u;
        directory[1].clusterCount = 2u;
        chunkByteSize = 256u + 1024u + 2048u;

        fixups[0] = ClusterPageFixupEntry{ 0u, 0u, 1u, kClusterPageInvalidIndex };
        fixups[1] = ClusterPageFixupEntry{ 1u, 0u, 0u, 0u };
        fixups[2] = ClusterPageFixupEntry{ 1u, 1u, 0u, 0u };
    }

    /// @brief Validates the tables.
    /// @return Result of `isValidClusterPageTables`.
    [[nodiscard]] bool isValid() const noexcept
    {
        return isValidClusterPageTables(
            header,
            gp::ConstVectorView<ClusterPageDirectoryEntry>(directory, 2u),
            gp::ConstVectorView<ClusterPageFixupEntry>(fixups, 3u),
            chunkByteSize
        );
    }
};

}   // namespace

TEST(ClusterPageTablesTest, AcceptsTablesThatFitTheChunk)
{
    const TwoPageTables tables{};
    EXPECT_TRUE(tables.isValid());
}

TEST(ClusterPageTablesTest, RejectsTableCountsThatDisagreeWithTheHeader)
{
    TwoPageTables tables{};
    EXPECT_FALSE(isValidClusterPageTables(
        tables.header,
        gp::ConstVectorView<ClusterPageDirectoryEntry>(tables.directory, 1u),
        gp::ConstVectorView<ClusterPageFixupEntry>(tables.fixups, 3u),
        tables.chunkByteSize
    ));
    EXPECT_FALSE(isValidClusterPageTables(
        tables.header,
        gp::ConstVectorView<ClusterPageDirectoryEntry>(tables.directory, 2u),
        gp::ConstVectorView<ClusterPageFixupEntry>(tables.fixups, 2u),
        tables.chunkByteSize
    ));
}

TEST(ClusterPageTablesTest, RejectsPageRangesOutsideTheChunk)
{
    {
        TwoPageTables tables{};
        --tables.chunkByteSize;   // Truncated chunk: the last page ends one byte past it.
        EXPECT_FALSE(tables.isValid());
    }
    {
        TwoPageTables tables{};
        tables.directory[1].storedOffset = 0xFFFFFFFFu;   // Would wrap a 32-bit sum back inside the chunk.
        EXPECT_FALSE(tables.isValid());
    }
    {
        TwoPageTables tables{};
        tables.header.pagesByteOffset = 0xFFFFFF00u;
        EXPECT_FALSE(tables.isValid());
    }
}

TEST(ClusterPageTablesTest, RejectsPageSizesOutsideHeaderAndMaxBytes)
{
    {
        TwoPageTables tables{};
        tables.directory[0].rawSize = sizeof(ClusterPageHeader) - 1u;
        tables.directory[0].storedSize = tables.directory[0].rawSize;
        EXPECT_FALSE(tables.isValid());
    }
    {
        TwoPageTables tables{};
        tables.directory[1].rawSize = kClusterPageMaxBytes + 16u;
        tables.directory[1].storedSize = tables.directory[1].rawSize;
        tables.chunkByteSize = 256u + 1024u + tables.directory[1].storedSize;
        EXPECT_FALSE(tables.isValid());
    }
    {
        // Uncompressed entry with storedSize != rawSize must be rejected.
        TwoPageTables tables{};
        tables.directory[1].storedSize = 512u;
        EXPECT_FALSE(tables.isValid());
    }
    {
        // Compressed entry with 0 < storedSize <= rawSize is accepted.
        TwoPageTables tables{};
        tables.directory[1].flags = ClusterPageFlags::StreamingPage | ClusterPageFlags::CompressedZstd;
        tables.directory[1].storedSize = 512u;
        tables.chunkByteSize = 256u + 1024u + 512u;
        EXPECT_TRUE(tables.isValid());
    }
    {
        // Compressed entry with storedSize == 0 or > rawSize must be rejected.
        TwoPageTables tables{};
        tables.directory[1].flags = ClusterPageFlags::StreamingPage | ClusterPageFlags::CompressedZstd;
        tables.directory[1].storedSize = 0u;
        EXPECT_FALSE(tables.isValid());

        tables.directory[1].storedSize = tables.directory[1].rawSize + 1u;
        tables.chunkByteSize = 256u + 1024u + tables.directory[1].storedSize;
        EXPECT_FALSE(tables.isValid());
    }
    {
        // Pre-v6 directoryEntrySize (0 or 32) must be rejected.
        TwoPageTables tables{};
        tables.header.directoryEntrySize = 0u;
        EXPECT_FALSE(tables.isValid());

        tables.header.directoryEntrySize = 32u;
        EXPECT_FALSE(tables.isValid());
    }
}

TEST(ClusterPageTablesTest, RejectsFixupsOutsidePagesSlotsOrGroups)
{
    {
        TwoPageTables tables{};
        tables.fixups[1].pageIndex = 2u;   // Only pages 0 and 1 exist.
        EXPECT_FALSE(tables.isValid());
    }
    {
        TwoPageTables tables{};
        tables.fixups[0].localClusterIndex = 1u;   // Page 0 holds one cluster.
        EXPECT_FALSE(tables.isValid());
    }
    {
        TwoPageTables tables{};
        tables.fixups[2].groupIndex = 2u;   // Only groups 0 and 1 exist.
        EXPECT_FALSE(tables.isValid());
    }
    {
        TwoPageTables tables{};
        tables.fixups[1].parentPageIndex = 5u;
        EXPECT_FALSE(tables.isValid());
    }
}

TEST(ClusterPageValidationTest, AcceptsAWellFormedPage)
{
    const OneClusterPage page{};
    EXPECT_TRUE(page.isValid());
}

TEST(ClusterPageValidationTest, RejectsPayloadsThatDisagreeWithTheirEntry)
{
    {
        const OneClusterPage page{};
        const gp::Vector<UInt8> bytes = page.serialize();
        EXPECT_FALSE(isValidClusterPage(page.entry, gp::ConstVectorView<UInt8>(bytes.data(), bytes.size() - 16u)));
        EXPECT_FALSE(isValidClusterPage(page.entry, gp::ConstVectorView<UInt8>(bytes.data(), 8u)));
    }
    {
        OneClusterPage page{};
        page.entry.clusterCount = 2u;
        EXPECT_FALSE(page.isValid());
    }
    {
        OneClusterPage page{};
        page.header.payloadBytes += 16u;   // Header claims more bytes than the entry and the payload hold.
        EXPECT_FALSE(page.isValid());
    }
}

TEST(ClusterPageValidationTest, RejectsInconsistentHeaders)
{
    OneClusterPage page{};
    page.header.boundsTableOffset = page.header.clusterTableOffset;   // Overlaps the cluster table.
    EXPECT_FALSE(page.isValid());
}

TEST(ClusterPageValidationTest, RejectsClusterRangesOutsideThePageStreams)
{
    {
        OneClusterPage page{};
        page.cluster.vertexOffset = 1u;   // [1, 4) is past the page's 3 vertices.
        EXPECT_FALSE(page.isValid());
    }
    {
        OneClusterPage page{};
        page.cluster.triangleOffset = 4u;   // Past the page's 4 triangle bytes.
        EXPECT_FALSE(page.isValid());
    }
    {
        OneClusterPage page{};
        page.cluster.vertexCount = static_cast<UInt8>(kMaxMeshletVertices + 1u);
        EXPECT_FALSE(page.isValid());
    }
    {
        OneClusterPage page{};
        page.cluster.triangleCount = static_cast<UInt8>(kMaxMeshletTriangles + 1u);
        EXPECT_FALSE(page.isValid());
    }
}

TEST(ClusterPageValidationTest, RejectsLocalTriangleIndicesPastTheClusterVertices)
{
    OneClusterPage page{};
    page.triangle[2] = 3u;   // The cluster has vertices 0..2.
    EXPECT_FALSE(page.isValid());
}

TEST(ClusterPageValidationTest, HeaderCheckDoesNotWrapHostileCounts)
{
    OneClusterPage page{};
    // 0x10000000 clusters * 16 B wraps to 0 in 32 bits, which made the old check accept this header.
    page.header.clusterCount = 0x10000000u;
    EXPECT_FALSE(validateClusterPageHeader(page.header));

    page = OneClusterPage{};
    page.header.vertexCount = 0x40000000u;   // * 4 B wraps to 0.
    EXPECT_FALSE(validateClusterPageHeader(page.header));
}

}   // namespace gp::rendercore::tests
