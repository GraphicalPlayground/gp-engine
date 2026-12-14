// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "templates/Enums.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Minimum recommended fixed streaming page size (64 KiB).
inline constexpr UInt32 kClusterPageMinBytes = 64u * 1024u;

/// @brief Hard upper bound on a single self-contained `ClusterPage` payload (128 KiB).
inline constexpr UInt32 kClusterPageMaxBytes = 128u * 1024u;

/// @brief Minimum byte alignment for sections inside a `ClusterPage` payload (16 bytes for `float4`/BDA loads).
inline constexpr UInt32 kClusterPageSectionAlignment = 16u;

/// @brief Logical page index reserved for the always-resident root cluster page.
inline constexpr UInt32 kClusterPageRootIndex = 0u;

/// @brief Sentinel logical page index representing "no page" (e.g. parent page of the DAG root).
inline constexpr UInt32 kClusterPageInvalidIndex = 0xFFFFFFFFu;

/// @brief Bitmask flags for `ClusterPageHeader::flags` and `ClusterPageDirectoryEntry::flags`.
enum class ClusterPageFlags : UInt32
{
    None = 0u,                  ///< No flags set.
    RootPage = 1u << 0u,        ///< Always-resident root page (never evicted by LRU; contains the DAG root cluster).
    StreamingPage = 1u << 1u,   ///< On-demand streaming page resident in the GPU geometry page pool.
    HasAttributes = 1u << 2u,   ///< Page embeds `UVScaleBias`, `VertexTangentFrame`, and `VertexUV` streams.
    CompressedZstd = 1u << 3u   ///< Page payload on disk is a standalone zstd frame (`storedSize` -> `rawSize`).
};

/// @brief Self-contained header at byte offset 0 of every `ClusterPage` binary payload (64 bytes, four `uint4` loads).
/// @details A `ClusterPage` packs a subset of DAG clusters together with their `Meshlet` descriptors (including
///          `materialSlot`), `MeshletBounds`, `ClusterPositionQuantization` frames, 32-bit `QuantizedClusterPosition`
///          vertices, 4-byte-aligned `UInt8x3` local triangle indices, and (when `ClusterPageFlags::HasAttributes` is
///          set) per-cluster `UVScaleBias`, per-vertex `VertexTangentFrame` (8 B), and per-vertex `VertexUV` (4 B)
///          into a single contiguous `<= 128 KiB` block. All `Meshlet::vertexOffset` and `Meshlet::triangleOffset`
///          values inside a page are page-local, so the GPU can rasterize and shade any resident page directly from
///          `GeometryPagePool` without external vertex-buffer indirections.
struct ClusterPageHeader
{
public:
    UInt32 pageIndex{ 0u };            ///< Logical page index within the mesh (`0` = always-resident root page).
    UInt32 clusterCount{ 0u };         ///< Number of clusters stored in this page.
    UInt32 vertexCount{ 0u };          ///< Total unique quantized vertices across all clusters in this page.
    UInt32 triangleBytes{ 0u };        ///< 4-byte-aligned byte size of packed `UInt8x3` local triangles.
    UInt32 clusterTableOffset{ 0u };   ///< Byte offset from page start to `Meshlet[clusterCount]`.
    UInt32 boundsTableOffset{ 0u };    ///< Byte offset from page start to `MeshletBounds[clusterCount]`.
    UInt32 quantTableOffset{ 0u };     ///< Byte offset from page start to `ClusterPositionQuantization[clusterCount]`.
    UInt32 positionStreamOffset{ 0u };   ///< Byte offset from page start to `QuantizedClusterPosition[vertexCount]`.
    UInt32 triangleStreamOffset{ 0u };   ///< Byte offset from page start to `UInt8[triangleBytes]`.
    UInt32 payloadBytes{ 0u };           ///< Total byte size of this page (`<= kClusterPageMaxBytes`).
    ClusterPageFlags flags{ ClusterPageFlags::None };   ///< Residency & attribute flags (`RootPage`, `HasAttributes`).
    UInt32 uvScaleBiasTableOffset{
        0u
    };   ///< Byte offset from page start to `UVScaleBias[clusterCount]` (0 if absent).
    UInt32 tangentStreamOffset{
        0u
    };   ///< Byte offset from page start to `VertexTangentFrame[vertexCount]` (0 if absent).
    UInt32 uv0StreamOffset{ 0u };   ///< Byte offset from page start to `VertexUV[vertexCount]` (0 if absent).
    UInt32 reserved0{ 0u };         ///< Reserved padding (0).
    UInt32 reserved1{ 0u };         ///< Reserved padding (0).
};

/// @brief Page directory entry locating one `ClusterPage` payload inside `asset::ChunkType::ClusterPages` (40 bytes).
/// @details Supports ranged asynchronous reads via `AssetIOThread` (`pagesByteOffset + storedOffset`, `storedSize`)
///          and per-page zstd decompression (`rawSize` when `ClusterPageFlags::CompressedZstd` is set). Also records
///          the LOD span and cluster/group ranges owned by the page.
struct ClusterPageDirectoryEntry
{
public:
    /// @brief Byte offset of this page's stored payload relative to `ClusterPagesChunkHeader::pagesByteOffset`.
    UInt32 storedOffset{ 0u };
    /// @brief Byte size of this page's stored payload on disk (zstd frame when `CompressedZstd`, else `rawSize`).
    UInt32 storedSize{ 0u };
    /// @brief Uncompressed `ClusterPage` payload byte size (`== ClusterPageHeader::payloadBytes <= 128 KiB`).
    UInt32 rawSize{ 0u };
    UInt32 firstCluster{ 0u };   ///< First DAG cluster index placed in this page (or minimum cluster index in page).
    UInt32 clusterCount{ 0u };   ///< Number of clusters stored in this page.
    UInt32 groupOffset{ 0u };    ///< First DAG `ClusterGroup` index assigned to this page (or minimum group index).
    UInt32 groupCount{ 0u };     ///< Number of `ClusterGroup`s assigned to this page.
    UInt16 minLodLevel{ 0u };    ///< Finest `ClusterGroup::lodLevel` present in this page.
    UInt16 maxLodLevel{ 0u };    ///< Coarsest `ClusterGroup::lodLevel` present in this page.
    ClusterPageFlags flags{ ClusterPageFlags::None };   ///< Residency, attribute & compression flags.
    UInt32 reserved{ 0u };                              ///< Reserved padding for 8-byte alignment (0).
};

/// @brief Cluster-to-page fixup entry mapping one logical DAG cluster to its owning page and local slot (16 bytes).
/// @details Used by the GPU page residency table (`RND-1202`) and async streaming feedback loop (`RND-1203`) to locate
///          a cluster inside its resident physical page slot and trace parent-page residency dependencies.
struct ClusterPageFixupEntry
{
public:
    UInt32 pageIndex{ kClusterPageInvalidIndex };   ///< Logical page index (`0 .. pageCount - 1`).
    UInt32 localClusterIndex{ 0u };   ///< Cluster index inside `pageIndex` (`0 .. page.clusterCount - 1`).
    UInt32 groupIndex{ 0u };          ///< Owning `ClusterGroup` index in the mesh's `ClusterDag`.
    UInt32 parentPageIndex{
        kClusterPageInvalidIndex
    };   ///< Parent group's logical page index (`kClusterPageInvalidIndex` for root).
};

/// @brief Header at byte offset 0 of a serialized `asset::ChunkType::ClusterPages` chunk in `GPMS` (48 bytes).
/// @details Chunk layout: header, directory, fixups, dependency ranges, dependency page list, then the 16-byte aligned
///          page payloads. A reader rejects any `directoryByteOffset` smaller than `sizeof(ClusterPagesChunkHeader)`:
///          that is a chunk cooked before the dependency tables existed (32-byte header).
struct ClusterPagesChunkHeader
{
public:
    UInt32 pageCount{ 0u };             ///< Total logical pages (`>= 1`; page 0 is always the root page).
    UInt32 rootPageCount{ 0u };         ///< Number of always-resident root pages `[0 .. rootPageCount - 1]` (`>= 1`).
    UInt32 clusterCount{ 0u };          ///< Total clusters across all pages (matches `ClusterDagHeader::clusterCount`).
    UInt32 groupCount{ 0u };            ///< Total groups across all pages (matches `ClusterDagHeader::groupCount`).
    UInt32 maxPageBytes{ 0u };          ///< Maximum byte budget used when packing pages (`<= kClusterPageMaxBytes`).
    UInt32 directoryByteOffset{ 0u };   ///< Byte offset from chunk start to `ClusterPageDirectoryEntry[pageCount]`.
    UInt32 fixupByteOffset{ 0u };       ///< Byte offset from chunk start to `ClusterPageFixupEntry[clusterCount]`.
    UInt32 pagesByteOffset{ 0u };       ///< Byte offset from chunk start to contiguous `ClusterPage` payloads.
    UInt32 dependencyRangeByteOffset{ 0u };   ///< Byte offset to `ClusterPageDependencyRange[pageCount]`.
    UInt32 dependencyPageByteOffset{ 0u };    ///< Byte offset to `UInt32[dependencyPageCount]` logical page indices.
    UInt32 dependencyPageCount{ 0u };         ///< Total entries in the flat dependency page list.
    /// @brief Byte size of one `ClusterPageDirectoryEntry` (`sizeof(ClusterPageDirectoryEntry)` = 40; rejects v5).
    UInt32 directoryEntrySize{ sizeof(ClusterPageDirectoryEntry) };
};

/// @brief Aligns a byte offset up to `alignment` (power of two).
/// @param[in] value Unaligned byte offset.
/// @param[in] alignment Power-of-two alignment in bytes.
/// @return Aligned byte offset.
[[nodiscard]] constexpr UInt32 alignClusterPageOffset(const UInt32 value, const UInt32 alignment) noexcept
{
    return (value + (alignment - 1u)) & ~(alignment - 1u);
}

/// @brief Validates internal layout consistency of a `ClusterPageHeader`.
/// @details Every size is computed in 64 bits, so hostile counts (for example `clusterCount = 0x10000000`) cannot
///          wrap a 32-bit product into a small, falsely valid section size.
/// @param[in] header Page header to check.
/// @param[in] maxAllowedBytes Upper bound on `header.payloadBytes` (clamped to `kClusterPageMaxBytes`).
/// @return True iff all section offsets are aligned, non-overlapping, and fit within `header.payloadBytes`.
[[nodiscard]] constexpr bool validateClusterPageHeader(
    const ClusterPageHeader& header, const UInt32 maxAllowedBytes = kClusterPageMaxBytes
) noexcept
{
    const UInt32 limit = (maxAllowedBytes <= kClusterPageMaxBytes) ? maxAllowedBytes : kClusterPageMaxBytes;
    if (header.clusterCount == 0u || header.payloadBytes < sizeof(ClusterPageHeader) || header.payloadBytes > limit)
    {
        return false;
    }
    if ((header.triangleBytes % kMeshletTriangleAlignment) != 0u)
    {
        return false;
    }
    const UInt64 clusterCount = header.clusterCount;
    const UInt64 vertexCount = header.vertexCount;
    const UInt64 clusterTableEnd = static_cast<UInt64>(header.clusterTableOffset) + clusterCount * sizeof(Meshlet);
    const UInt64 boundsTableEnd = static_cast<UInt64>(header.boundsTableOffset) + clusterCount * sizeof(MeshletBounds);
    const UInt64 quantTableEnd =
        static_cast<UInt64>(header.quantTableOffset) + clusterCount * sizeof(ClusterPositionQuantization);
    const UInt64 positionStreamEnd =
        static_cast<UInt64>(header.positionStreamOffset) + vertexCount * sizeof(QuantizedClusterPosition);
    const UInt64 triangleStreamEnd = static_cast<UInt64>(header.triangleStreamOffset) + header.triangleBytes;

    if (header.clusterTableOffset < sizeof(ClusterPageHeader) || header.boundsTableOffset < clusterTableEnd ||
        header.quantTableOffset < boundsTableEnd || header.positionStreamOffset < quantTableEnd ||
        header.triangleStreamOffset < positionStreamEnd || triangleStreamEnd > header.payloadBytes)
    {
        return false;
    }
    if ((static_cast<UInt32>(header.flags) & static_cast<UInt32>(ClusterPageFlags::HasAttributes)) != 0u)
    {
        const UInt64 uvScaleBiasEnd =
            static_cast<UInt64>(header.uvScaleBiasTableOffset) + clusterCount * sizeof(UVScaleBias);
        const UInt64 tangentStreamEnd =
            static_cast<UInt64>(header.tangentStreamOffset) + vertexCount * sizeof(VertexTangentFrame);
        const UInt64 uv0StreamEnd = static_cast<UInt64>(header.uv0StreamOffset) + vertexCount * sizeof(VertexUV);
        if (header.uvScaleBiasTableOffset < triangleStreamEnd || header.tangentStreamOffset < uvScaleBiasEnd ||
            header.uv0StreamOffset < tangentStreamEnd || uv0StreamEnd > header.payloadBytes)
        {
            return false;
        }
    }
    return true;
}

static_assert(sizeof(ClusterPageHeader) == 64u);
static_assert(std::is_trivially_copyable_v<ClusterPageHeader>);
static_assert(offsetof(ClusterPageHeader, clusterTableOffset) == 16u);
static_assert(offsetof(ClusterPageHeader, triangleStreamOffset) == 32u);
static_assert(offsetof(ClusterPageHeader, tangentStreamOffset) == 48u);

static_assert(sizeof(ClusterPageDirectoryEntry) == 40u);
static_assert(std::is_trivially_copyable_v<ClusterPageDirectoryEntry>);
static_assert(offsetof(ClusterPageDirectoryEntry, storedOffset) == 0u);
static_assert(offsetof(ClusterPageDirectoryEntry, storedSize) == 4u);
static_assert(offsetof(ClusterPageDirectoryEntry, rawSize) == 8u);
static_assert(offsetof(ClusterPageDirectoryEntry, groupOffset) == 20u);
static_assert(offsetof(ClusterPageDirectoryEntry, flags) == 32u);

static_assert(sizeof(ClusterPageFixupEntry) == 16u);
static_assert(std::is_trivially_copyable_v<ClusterPageFixupEntry>);
static_assert(offsetof(ClusterPageFixupEntry, parentPageIndex) == 12u);

static_assert(sizeof(ClusterPagesChunkHeader) == 48u);
static_assert(std::is_trivially_copyable_v<ClusterPagesChunkHeader>);
static_assert(offsetof(ClusterPagesChunkHeader, maxPageBytes) == 16u);
static_assert(offsetof(ClusterPagesChunkHeader, pagesByteOffset) == 28u);
static_assert(offsetof(ClusterPagesChunkHeader, dependencyRangeByteOffset) == 32u);
static_assert(offsetof(ClusterPagesChunkHeader, dependencyPageCount) == 40u);
static_assert(offsetof(ClusterPagesChunkHeader, directoryEntrySize) == 44u);

}   // namespace gp::rendercore

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rendercore::ClusterPageFlags);
