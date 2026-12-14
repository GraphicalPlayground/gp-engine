// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetBlobWriter.hpp"
#include "ClusterDagCooker.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerMesh.hpp"
#include "CoreMinimal.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/ClusterPageDependencies.hpp"
#include "geometry/VertexStreams.hpp"
#include "io/AssetCompression.hpp"

namespace gp::cooker
{

/// @brief Minimum configurable byte budget for a single `ClusterPage` (allows compact multi-page unit tests).
inline constexpr UInt32 kClusterPageMinConfigurableBytes = 1024u;

/// @brief Configuration for packing a `ClusterDagData` into fixed-size streaming `ClusterPage`s (`RC-1201`).
struct ClusterPageCookSettings
{
public:
    /// @brief Maximum byte budget per self-contained `ClusterPage` (`<= rendercore::kClusterPageMaxBytes`, 128 KiB).
    UInt32 maxPageBytes{ rendercore::kClusterPageMaxBytes };
    /// @brief Compress each page payload independently as a standalone zstd frame (`ClusterPageFlags::CompressedZstd`).
    /// @details Pages whose zstd frame is not smaller than their raw payload are stored uncompressed.
    bool compressPages{ true };
    /// @brief Zstd compression level used when `compressPages` is true.
    Int32 compressionLevel{ asset::kDefaultZstdCompressionLevel };
};

/// @brief One self-contained binary `ClusterPage` payload (`bytes.size() == header.payloadBytes <= 128 KiB`).
struct ClusterPageBlob
{
public:
    rendercore::ClusterPageHeader header{};   ///< Copy of the header stored at offset 0 of `bytes`.
    gp::Vector<UInt8> bytes{};                ///< Uncompressed self-contained binary page payload ready for GPU upload.
    gp::Vector<UInt8> storedBytes{};   ///< Standalone zstd frame on disk when `CompressedZstd` is set (else empty).
};

/// @brief Complete paged representation of a `ClusterDagData`, ready for `asset::ChunkType::ClusterPages` in `GPMS`.
struct ClusterPagesData
{
public:
    rendercore::ClusterPagesChunkHeader header{};                    ///< Chunk summary and section byte offsets.
    gp::Vector<rendercore::ClusterPageDirectoryEntry> directory{};   ///< Per-page byte offset, size, and LOD span.
    gp::Vector<rendercore::ClusterPageFixupEntry> fixups{};   ///< Per-cluster `(pageIndex, localCluster, parentPage)`.
    gp::Vector<rendercore::ClusterPageDependencyRange> dependencyRanges{};   ///< Per-page slice of `dependencyPages`.
    gp::Vector<UInt32> dependencyPages{};   ///< Flat parent + part page lists (see `ClusterPageDependencyRange`).
    gp::Vector<ClusterPageBlob> pages{};    ///< Self-contained `<= 128 KiB` binary page payloads.
};

/// @brief Optional per-vertex and per-cluster shading attribute streams packed into self-contained `ClusterPage`s.
/// @details When `tangentFrames` and `uv0` are non-empty (matching `positions.size()`), `buildClusterPages` embeds
///          per-cluster `UVScaleBias` (16 B), per-vertex `VertexTangentFrame` (8 B), and per-vertex `VertexUV` (4 B)
///          directly inside every `<= 128 KiB` page and sets `ClusterPageFlags::HasAttributes`.
struct ClusterPageAttributeStreams
{
public:
    gp::ConstVectorView<rendercore::VertexTangentFrame> tangentFrames{};   ///< Octahedral normal + tangent (8 B/vtx).
    gp::ConstVectorView<rendercore::VertexUV> uv0{};                       ///< Quantized UNorm16x2 UV0 (4 B/vtx).
    gp::ConstVectorView<rendercore::UVScaleBias> clusterUvScaleBias{};     ///< Per-cluster (or 1 shared) UVScaleBias.
};

/// @brief Packs a cooked `ClusterDagData` and its vertex positions into fixed-size `<= 128 KiB` `ClusterPage`s.
/// @details Algorithm:
///          1. Places the DAG root group (`dag.header.rootGroupIndex`) first into Page 0 (`ClusterPageFlags::RootPage`,
///             always resident in VRAM) followed by coarse top-of-DAG groups that fit within `settings.maxPageBytes`.
///          2. Packs remaining `ClusterGroup`s in descending `lodLevel` order into streaming pages (`1 .. N-1`,
///             `ClusterPageFlags::StreamingPage`), keeping sibling clusters of each group together whenever possible
///             and guaranteeing every page is strictly `<= settings.maxPageBytes <= 128 KiB`.
///          3. Quantizes each cluster's vertices into `QuantizedClusterPosition` (4 B/vertex) with page-local
///             `Meshlet::vertexOffset` and `Meshlet::triangleOffset`, making every page 100% self-contained.
///          4. Builds the `ClusterPageDirectoryEntry` table and `ClusterPageFixupEntry` cluster-to-page fixup table
///             (including `parentPageIndex` dependencies).
///          5. Builds the per-page dependency list (`ClusterPageDependencyRange`): parent pages (install gate,
///             eviction pin) followed by sibling part pages of split groups (group loaded bit).
/// @param[in] dag Source Cluster DAG produced by `buildClusterDag`.
/// @param[in] positions Mesh-local vertex positions indexed by `dag.clusterVertices`.
/// @param[in] settings Page packing settings (`maxPageBytes` in `[1024, 128 KiB]`).
/// @param[out] outPages Receives the packed pages, directory, and fixup table.
/// @return True on success, or false if inputs are malformed or a single cluster exceeds `maxPageBytes`.
[[nodiscard]] GP_COOKER_MESH_API bool buildClusterPages(
    const ClusterDagData& dag,
    gp::ConstVectorView<rendercore::VertexPosition> positions,
    const ClusterPageCookSettings& settings,
    ClusterPagesData& outPages
) noexcept;

/// @brief Packs a cooked `ClusterDagData` with full shading attributes (`VertexTangentFrame`, `VertexUV`,
///        `UVScaleBias`) into self-contained `<= 128 KiB` `ClusterPage`s (`NG-301`).
/// @param[in] dag Source Cluster DAG produced by `buildClusterDag`.
/// @param[in] positions Mesh-local vertex positions indexed by `dag.clusterVertices`.
/// @param[in] attributes Optional per-vertex tangent frames, UV0s, and per-cluster UV scale/bias.
/// @param[in] settings Page packing settings (`maxPageBytes` in `[1024, 128 KiB]`).
/// @param[out] outPages Receives the packed pages, directory, and fixup table.
/// @return True on success, or false if inputs are malformed or a single cluster exceeds `maxPageBytes`.
[[nodiscard]] GP_COOKER_MESH_API bool buildClusterPages(
    const ClusterDagData& dag,
    gp::ConstVectorView<rendercore::VertexPosition> positions,
    const ClusterPageAttributeStreams& attributes,
    const ClusterPageCookSettings& settings,
    ClusterPagesData& outPages
) noexcept;

/// @brief Validates `pages` against its source `dag` (page size caps, self-contained root page, fixup integrity).
/// @param[in] pages Packed `ClusterPagesData` to validate.
/// @param[in] dag Source `ClusterDagData` that `pages` was built from.
/// @return True iff every page `<= 128 KiB`, Page 0 is self-contained and holds the root group, and every cluster has
///         a valid 1-to-1 fixup entry with valid `parentPageIndex`, and every page's parent dependencies point at
///         strictly lower page indices (acyclic install gate).
[[nodiscard]] GP_COOKER_MESH_API bool
    validateClusterPages(const ClusterPagesData& pages, const ClusterDagData& dag) noexcept;

/// @brief Validates the per-page dependency tables of `pages` on their own (no source DAG needed).
/// @param[in] pages Packed or deserialized `ClusterPagesData`.
/// @return True iff there is one `ClusterPageDependencyRange` per page, every range lies inside `dependencyPages`,
///         every parent page index is strictly lower than its page, and every part page is another valid page.
[[nodiscard]] GP_COOKER_MESH_API bool validateClusterPageDependencies(const ClusterPagesData& pages) noexcept;

/// @brief Serializes `pages` into the binary payload stored in `asset::ChunkType::ClusterPages`.
/// @param[in] pages Packed `ClusterPagesData`.
/// @param[out] outBytes Receives the serialized little-endian byte stream.
/// @return True on success, or false if `pages` is inconsistent.
[[nodiscard]] GP_COOKER_MESH_API bool
    serializeClusterPages(const ClusterPagesData& pages, gp::Vector<UInt8>& outBytes) noexcept;

/// @brief Deserializes a `ClusterPagesData` from a `asset::ChunkType::ClusterPages` payload.
/// @param[in] bytes Raw chunk bytes.
/// @param[out] outPages Receives the validated `ClusterPagesData`.
/// @return True if `bytes` is structurally valid, false otherwise.
[[nodiscard]] GP_COOKER_MESH_API bool
    deserializeClusterPages(gp::ConstVectorView<UInt8> bytes, ClusterPagesData& outPages) noexcept;

/// @brief Serializes `pages` and appends it as an `asset::ChunkType::ClusterPages` chunk to `writer`.
/// @param[in] pages Packed `ClusterPagesData`.
/// @param[in,out] writer Blob writer receiving the chunk.
/// @return True on success.
[[nodiscard]] GP_COOKER_MESH_API bool
    writeClusterPagesChunk(const ClusterPagesData& pages, AssetBlobWriter& writer) noexcept;

}   // namespace gp::cooker
