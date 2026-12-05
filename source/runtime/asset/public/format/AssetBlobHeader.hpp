// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"   // IWYU pragma: keep
#include "AssetTypes.hpp"
#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::asset
{

/// @brief Current cooked container version; readers refuse any other.
inline constexpr UInt16 kAssetBlobFormatVersion = 1u;

/// @brief Alignment of the dependency table, the chunk table and every chunk payload inside a blob.
/// @details 16 bytes lets a reader view any payload as `float4`-aligned `rendercore` structs in place.
inline constexpr UInt64 kAssetBlobAlignment = 16u;

/// @brief Alignment a blob buffer needs in memory before its tables and payloads can be viewed in place.
/// @details Lower than `kAssetBlobAlignment` because engine byte vectors only guarantee 8 bytes; every payload
///          struct (`AssetId`, `MipEntry`, `rendercore` layouts) needs at most 8.
inline constexpr UInt64 kAssetBlobMemoryAlignment = 8u;

/// @brief Fixed 64-byte header at offset 0 of every cooked blob (little-endian, offsets instead of pointers).
/// @details Layout of a blob:
///          `AssetBlobHeader | AssetId[dependencyCount] | pad | AssetBlobChunk[chunkCount] | pad | chunk payloads`.
///          Every offset is from the start of the file, so a chunk can be read alone by byte range.
struct alignas(16) AssetBlobHeader
{
public:
    UInt32 magic{ 0u };                                //<! `AssetType` 4CC.
    UInt16 formatVersion{ kAssetBlobFormatVersion };   //<! `kAssetBlobFormatVersion`.
    UInt16 headerSize{ 64u };                          //<! `sizeof(AssetBlobHeader)`.
    UInt32 cookerVersion{ 0u };                        //<! Version of the cooker that wrote the payload.
    UInt32 flags{ 0u };                                //<! Reserved; always 0 in v1.
    AssetId assetId{ kInvalidAssetId };                //<! Id of the asset this blob holds.
    UInt64 sourceHash{ 0u };                           //<! DDC key: hash of source bytes, settings and platform.
    UInt32 dependencyCount{ 0u };                      //<! Entries in the `AssetId` dependency table.
    UInt32 dependencyOffset{ 0u };                     //<! File offset of the dependency table.
    UInt32 chunkCount{ 0u };                           //<! Entries in the chunk table.
    UInt32 chunkTableOffset{ 0u };                     //<! File offset of the chunk table.
    UInt64 totalSize{ 0u };                            //<! Size of the whole file in bytes.
    UInt64 reserved{ 0u };                             //<! Explicit padding to 64 bytes; always 0.
};

static_assert(sizeof(AssetBlobHeader) == 64, "AssetBlobHeader must be 64 bytes.");
static_assert(offsetof(AssetBlobHeader, assetId) == 16, "assetId must be 8-byte aligned at offset 16.");
static_assert(offsetof(AssetBlobHeader, totalSize) == 48, "totalSize must follow the table fields.");
static_assert(std::is_trivially_copyable_v<AssetBlobHeader>);

}   // namespace gp::asset
