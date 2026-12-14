// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterPage.hpp"
#include "RenderCore.hpp"

namespace gp::rendercore
{

/// @brief Checks the tables of a cooked `ClusterPages` chunk against the chunk itself (trust boundary).
/// @details A cooked file is untrusted input: the GPU later reads page slots, cluster slots and fixups with no bounds
///          check of its own. This function guarantees, before anything is uploaded or fetched:
///          - `header.directoryEntrySize` equals `sizeof(ClusterPageDirectoryEntry)`;
///          - one directory entry per page, each `rawSize` in `[sizeof(ClusterPageHeader), kClusterPageMaxBytes]`,
///            `storedSize` non-zero (equal to `rawSize` when uncompressed, or `<= rawSize` when `CompressedZstd`);
///          - every stored page byte range `pagesByteOffset + storedOffset + storedSize` inside the chunk, so a
///            ranged file read never leaves the chunk;
///          - one fixup per cluster, each naming a real page, a cluster slot inside that page's `clusterCount`, a real
///            group, and a real parent page (or `kClusterPageInvalidIndex`).
///          It does not read page payloads: pair it with `isValidClusterPage` for each page.
/// @note Cost is O(pageCount + clusterCount); every sum is computed in 64 bits.
/// @param[in] header Chunk header, already copied out of the chunk.
/// @param[in] directory `header.pageCount` directory entries.
/// @param[in] fixups `header.clusterCount` cluster-to-page fixups.
/// @param[in] chunkByteSize Byte size of the whole (decompressed) chunk.
/// @return True if every directory range and every fixup is inside its bounds.
[[nodiscard]] GP_RENDERCORE_API bool isValidClusterPageTables(
    const ClusterPagesChunkHeader& header,
    const gp::ConstVectorView<ClusterPageDirectoryEntry> directory,
    const gp::ConstVectorView<ClusterPageFixupEntry> fixups,
    const USize chunkByteSize
) noexcept;

/// @brief Checks one cooked `ClusterPage` payload against its directory entry and itself (trust boundary).
/// @details Reads the page header and every cluster slot of the payload and guarantees:
///          - the header passes `validateClusterPageHeader`, its `payloadBytes` equals the payload size and the entry's
///            `rawSize`, and its `clusterCount` equals the entry's;
///          - every cluster has at most `kMaxMeshletVertices` vertices and `kMaxMeshletTriangles` triangles, and its
///            vertex range and `triangleCount * 3` triangle bytes lie inside the page's streams;
///          - every local triangle index is below its cluster's vertex count.
///          After this, any cluster of the page can be rasterized from its physical slot without reading outside it.
/// @note Payload bytes are read through `copyMemory`, so the view needs no particular alignment.
/// @param[in] entry Directory entry of the page.
/// @param[in] pageBytes Exactly the decompressed page payload (`entry.rawSize` bytes).
/// @return True if the page is self-consistent and matches `entry`.
[[nodiscard]] GP_RENDERCORE_API bool
    isValidClusterPage(const ClusterPageDirectoryEntry& entry, const gp::ConstVectorView<UInt8> pageBytes) noexcept;

}   // namespace gp::rendercore
