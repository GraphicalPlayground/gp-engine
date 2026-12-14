// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "format/AssetBlobChunk.hpp"
#include "format/AssetBlobHeader.hpp"

namespace gp::asset
{

/// @brief Reason a cooked blob was rejected.
enum class AssetBlobError : UInt8
{
    None = 0,             //<! The blob is valid.
    TooSmall,             //<! Fewer bytes than a header.
    Misaligned,           //<! The buffer is not 8-byte aligned, so tables cannot be viewed in place.
    BadMagic,             //<! `magic` is not the expected `AssetType`.
    BadVersion,           //<! `formatVersion` is not `kAssetBlobFormatVersion`.
    BadHeaderSize,        //<! `headerSize` is not 64.
    SizeMismatch,         //<! `totalSize` differs from the buffer size.
    BadDependencyTable,   //<! The dependency table is misaligned or out of bounds.
    BadChunkTable,        //<! The chunk table is misaligned or out of bounds.
    BadChunkRange,        //<! A chunk overlaps the header or runs past `totalSize`, or is misaligned.
    BadCompression        //<! Unknown compression, or `None` with `storedSize != rawSize`.
};

/// @brief Returns a readable name for an `AssetBlobError`.
/// @param[in] error Error to name.
/// @return Static string such as `"BadMagic"`.
[[nodiscard]] GP_ASSET_API gp::StringView toString(const AssetBlobError error) noexcept;

/// @brief Read-only view over a validated cooked blob.
/// @details Built only by `validateAssetBlob`, so every table and chunk range it hands out is in bounds. It does
///          not own the bytes: they must outlive the view.
class GP_ASSET_API AssetBlobView
{
public:
    /// @brief Returns the blob header.
    /// @return The header copied out of the blob.
    [[nodiscard]] const AssetBlobHeader& getHeader() const noexcept;

    /// @brief Returns the `AssetId`s this asset depends on.
    /// @return View of the dependency table.
    [[nodiscard]] gp::ConstVectorView<AssetId> getDependencies() const noexcept;

    /// @brief Returns the chunk table.
    /// @return View of every chunk entry, unknown types included.
    [[nodiscard]] gp::ConstVectorView<AssetBlobChunk> getChunks() const noexcept;

    /// @brief Finds the first chunk of a type.
    /// @param[in] type Chunk type to look for.
    /// @return The chunk entry, or nullptr if the blob has none.
    [[nodiscard]] const AssetBlobChunk* findChunk(const ChunkType type) const noexcept;

    /// @brief Returns the stored bytes of a chunk.
    /// @param[in] chunk Entry from `getChunks()` or `findChunk()`.
    /// @return View of `[offset, offset + storedSize)` inside the blob.
    [[nodiscard]] gp::ConstVectorView<UInt8> getChunkBytes(const AssetBlobChunk& chunk) const noexcept;

    /// @brief Returns the stored bytes of the first chunk of a type when it is uncompressed.
    /// @param[in] type Chunk type to look for.
    /// @return View of the raw bytes, or an empty view if the chunk is missing or compressed.
    [[nodiscard]] gp::ConstVectorView<UInt8> getRawChunkBytes(const ChunkType type) const noexcept;

private:
    friend GP_ASSET_API AssetBlobError
        validateAssetBlob(gp::ConstVectorView<UInt8>, AssetType, AssetBlobView&) noexcept;

    gp::ConstVectorView<UInt8> m_bytes{};
    AssetBlobHeader m_header{};
};

/// @brief Validates an entire cooked blob and builds a view over it.
/// @details Checks, in order: size, 16-byte alignment of the buffer, magic, version, header size, `totalSize`,
///          then the dependency and chunk tables, then every chunk range and compression field. All range checks
///          are overflow-safe. Cooked files are untrusted input: nothing in the blob is read through a view before
///          this returns `None`.
/// @param[in] bytes The whole file.
/// @param[in] expectedType Required `AssetType`.
/// @param[out] outView Receives the view when the blob is valid; untouched otherwise.
/// @return `AssetBlobError::None` when valid, else the first failed check.
[[nodiscard]] GP_ASSET_API AssetBlobError
    validateAssetBlob(gp::ConstVectorView<UInt8> bytes, AssetType expectedType, AssetBlobView& outView) noexcept;

/// @brief Views an uncompressed chunk payload as an array of `T`.
/// @param[in] bytes Chunk bytes from `AssetBlobView` (8-byte aligned in memory after `validateAssetBlob`).
/// @param[out] outElements Receives the typed view.
/// @return False if the byte count is not a whole number of `T`.
template <typename T>
[[nodiscard]] bool viewChunkAs(const gp::ConstVectorView<UInt8> bytes, gp::ConstVectorView<T>& outElements) noexcept
{
    static_assert(alignof(T) <= kAssetBlobMemoryAlignment, "Chunk payloads are only 8-byte aligned in memory.");
    if (bytes.size() % sizeof(T) != 0u)
    {
        return false;
    }

    outElements = gp::ConstVectorView<T>(reinterpret_cast<const T*>(bytes.data()), bytes.size() / sizeof(T));
    return true;
}

}   // namespace gp::asset
