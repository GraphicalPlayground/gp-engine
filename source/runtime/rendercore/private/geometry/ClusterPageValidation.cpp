// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/ClusterPageValidation.hpp"
#include "memory/Memory.hpp"

namespace gp::rendercore
{

namespace
{

/// @brief Checks one cluster slot of a page against the page's streams.
/// @param[in] header Validated page header.
/// @param[in] pageBytes Page payload.
/// @param[in] cluster Cluster copied out of the page's cluster table.
/// @return True if the cluster's vertex range, triangle range and local triangle indices stay inside the page.
[[nodiscard]] bool isValidPageCluster(
    const ClusterPageHeader& header, const gp::ConstVectorView<UInt8> pageBytes, const Meshlet& cluster
) noexcept
{
    const UInt64 triangleIndexCount = static_cast<UInt64>(cluster.triangleCount) * 3u;
    if (cluster.vertexCount > kMaxMeshletVertices || cluster.triangleCount > kMaxMeshletTriangles ||
        static_cast<UInt64>(cluster.vertexOffset) + cluster.vertexCount > header.vertexCount ||
        static_cast<UInt64>(cluster.triangleOffset) + triangleIndexCount > header.triangleBytes)
    {
        return false;
    }

    // `validateClusterPageHeader` put the triangle stream inside the payload, so these reads are in bounds.
    const UInt8* const triangles = pageBytes.data() + header.triangleStreamOffset + cluster.triangleOffset;
    for (UInt64 i = 0u; i < triangleIndexCount; ++i)
    {
        if (triangles[i] >= cluster.vertexCount)
        {
            return false;
        }
    }
    return true;
}

}   // namespace

bool isValidClusterPageTables(
    const ClusterPagesChunkHeader& header,
    const gp::ConstVectorView<ClusterPageDirectoryEntry> directory,
    const gp::ConstVectorView<ClusterPageFixupEntry> fixups,
    const USize chunkByteSize
) noexcept
{
    if (header.directoryEntrySize != sizeof(ClusterPageDirectoryEntry) || directory.size() != header.pageCount ||
        fixups.size() != header.clusterCount)
    {
        return false;
    }

    for (const ClusterPageDirectoryEntry& entry: directory)
    {
        const bool isCompressed = (entry.flags & ClusterPageFlags::CompressedZstd) != ClusterPageFlags::None;
        const bool isStoredSizeValid = isCompressed ? (entry.storedSize > 0u && entry.storedSize <= entry.rawSize)
                                                    : (entry.storedSize == entry.rawSize);
        const UInt64 pageEnd = static_cast<UInt64>(header.pagesByteOffset) + entry.storedOffset + entry.storedSize;
        if (entry.rawSize < sizeof(ClusterPageHeader) || entry.rawSize > kClusterPageMaxBytes || !isStoredSizeValid ||
            pageEnd > chunkByteSize)
        {
            return false;
        }
    }

    for (const ClusterPageFixupEntry& fixup: fixups)
    {
        const bool hasValidParent =
            fixup.parentPageIndex == kClusterPageInvalidIndex || fixup.parentPageIndex < header.pageCount;
        if (fixup.pageIndex >= header.pageCount || fixup.localClusterIndex >= directory[fixup.pageIndex].clusterCount ||
            fixup.groupIndex >= header.groupCount || !hasValidParent)
        {
            return false;
        }
    }
    return true;
}

bool isValidClusterPage(const ClusterPageDirectoryEntry& entry, const gp::ConstVectorView<UInt8> pageBytes) noexcept
{
    if (pageBytes.size() < sizeof(ClusterPageHeader) || pageBytes.size() != entry.rawSize)
    {
        return false;
    }

    ClusterPageHeader header{};
    gp::memory::copyMemory(&header, pageBytes.data(), sizeof(ClusterPageHeader));
    if (!validateClusterPageHeader(header) || header.payloadBytes != pageBytes.size() ||
        header.clusterCount != entry.clusterCount)
    {
        return false;
    }

    for (UInt32 c = 0u; c < header.clusterCount; ++c)
    {
        Meshlet cluster{};
        gp::memory::copyMemory(
            &cluster,
            pageBytes.data() + header.clusterTableOffset + static_cast<USize>(c) * sizeof(Meshlet),
            sizeof(Meshlet)
        );
        if (!isValidPageCluster(header, pageBytes, cluster))
        {
            return false;
        }
    }
    return true;
}

}   // namespace gp::rendercore
