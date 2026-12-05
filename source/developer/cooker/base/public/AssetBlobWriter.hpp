// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerBase.hpp"
#include "CoreMinimal.hpp"
#include "format/AssetBlobHeader.hpp"

namespace gp::cooker
{

/// @brief Builds one cooked blob (`AssetBlobHeader` + dependency table + chunk table + payloads) in memory.
/// @details Chunks are appended in call order; every table and payload starts on a `kAssetBlobAlignment` boundary,
///          so the result always passes `asset::validateAssetBlob`.
/// @note shortcut: chunks are always stored uncompressed (`ChunkCompression::None`); add per-chunk zstd here once
///       `asset` gains the zstd decoder (AST-601).
class GP_COOKER_BASE_API AssetBlobWriter
{
public:
    /// @brief Starts a blob.
    /// @param[in] type Asset type, written as the magic.
    /// @param[in] id Asset id.
    /// @param[in] sourceHash DDC key hash from `CookContext::makeSourceHash`.
    /// @param[in] cookerVersion Version of the cooker producing the payload.
    AssetBlobWriter(
        const asset::AssetType type, const asset::AssetId id, const UInt64 sourceHash, const UInt32 cookerVersion
    ) noexcept;

    /// @brief Records an asset this one depends on; duplicates are ignored.
    /// @param[in] id Dependency id; `kInvalidAssetId` is ignored.
    void addDependency(const asset::AssetId id) noexcept;

    /// @brief Appends a chunk (the bytes are copied).
    /// @param[in] type Chunk type.
    /// @param[in] bytes Raw payload.
    void addChunk(const asset::ChunkType type, const gp::ConstVectorView<UInt8> bytes) noexcept;

    /// @brief Appends a chunk made of an array of trivially copyable elements.
    /// @param[in] type Chunk type.
    /// @param[in] elements Payload elements.
    template <typename T>
    void addChunkOf(const asset::ChunkType type, const gp::ConstVectorView<T> elements) noexcept
    {
        addChunk(
            type,
            gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(elements.data()), elements.size() * sizeof(T))
        );
    }

    /// @brief Serializes the blob.
    /// @return The whole file.
    [[nodiscard]] gp::Vector<UInt8> finish() const noexcept;

private:
    struct PendingChunk
    {
        asset::ChunkType type{ asset::ChunkType::Unknown };
        UInt64 payloadOffset{ 0u };
        UInt64 size{ 0u };
    };

    asset::AssetBlobHeader m_header{};
    gp::Vector<asset::AssetId> m_dependencies{};
    gp::Vector<PendingChunk> m_chunks{};
    gp::Vector<UInt8> m_payload{};
};

}   // namespace gp::cooker
