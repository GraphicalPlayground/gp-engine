// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "format/AssetBlobValidation.hpp"
#include "memory/Memory.hpp"

namespace gp::asset
{

namespace
{

/// @brief Checks that `[offset, offset + size)` lies inside `[begin, end)` without overflowing.
/// @param[in] offset Range start.
/// @param[in] size Range length.
/// @param[in] begin First allowed byte.
/// @param[in] end One past the last allowed byte.
/// @return True if the range is inside the bounds.
[[nodiscard]] constexpr bool
    isRangeInside(const UInt64 offset, const UInt64 size, const UInt64 begin, const UInt64 end) noexcept
{
    return offset >= begin && offset <= end && size <= end - offset;
}

/// @brief Checks that a value is a multiple of `kAssetBlobAlignment`.
/// @param[in] value Offset to test.
/// @return True if aligned.
[[nodiscard]] constexpr bool isBlobAligned(const UInt64 value) noexcept
{
    return (value % kAssetBlobAlignment) == 0u;
}

}   // namespace

gp::StringView toString(const AssetBlobError error) noexcept
{
    switch (error)
    {
    case AssetBlobError::None:
        return "None";
    case AssetBlobError::TooSmall:
        return "TooSmall";
    case AssetBlobError::Misaligned:
        return "Misaligned";
    case AssetBlobError::BadMagic:
        return "BadMagic";
    case AssetBlobError::BadVersion:
        return "BadVersion";
    case AssetBlobError::BadHeaderSize:
        return "BadHeaderSize";
    case AssetBlobError::SizeMismatch:
        return "SizeMismatch";
    case AssetBlobError::BadDependencyTable:
        return "BadDependencyTable";
    case AssetBlobError::BadChunkTable:
        return "BadChunkTable";
    case AssetBlobError::BadChunkRange:
        return "BadChunkRange";
    case AssetBlobError::BadCompression:
        return "BadCompression";
    default:
        break;
    }
    return "Unknown";
}

const AssetBlobHeader& AssetBlobView::getHeader() const noexcept
{
    return m_header;
}

gp::ConstVectorView<AssetId> AssetBlobView::getDependencies() const noexcept
{
    return gp::ConstVectorView<AssetId>(
        reinterpret_cast<const AssetId*>(m_bytes.data() + m_header.dependencyOffset), m_header.dependencyCount
    );
}

gp::ConstVectorView<AssetBlobChunk> AssetBlobView::getChunks() const noexcept
{
    return gp::ConstVectorView<AssetBlobChunk>(
        reinterpret_cast<const AssetBlobChunk*>(m_bytes.data() + m_header.chunkTableOffset), m_header.chunkCount
    );
}

const AssetBlobChunk* AssetBlobView::findChunk(const ChunkType type) const noexcept
{
    for (const AssetBlobChunk& chunk: getChunks())
    {
        if (chunk.type == type)
        {
            return &chunk;
        }
    }
    return nullptr;
}

gp::ConstVectorView<UInt8> AssetBlobView::getChunkBytes(const AssetBlobChunk& chunk) const noexcept
{
    return m_bytes.slice(static_cast<gp::USize>(chunk.offset), static_cast<gp::USize>(chunk.storedSize));
}

gp::ConstVectorView<UInt8> AssetBlobView::getRawChunkBytes(const ChunkType type) const noexcept
{
    const AssetBlobChunk* const chunk = findChunk(type);
    if (chunk == nullptr || chunk->compression != ChunkCompression::None)
    {
        return {};
    }
    return getChunkBytes(*chunk);
}

AssetBlobError validateAssetBlob(
    const gp::ConstVectorView<UInt8> bytes, const AssetType expectedType, AssetBlobView& outView
) noexcept
{
    if (bytes.size() < sizeof(AssetBlobHeader))
    {
        return AssetBlobError::TooSmall;
    }
    if ((reinterpret_cast<UIntPtr>(bytes.data()) % kAssetBlobMemoryAlignment) != 0u)
    {
        return AssetBlobError::Misaligned;
    }

    AssetBlobHeader header{};
    gp::memory::copyMemory(&header, bytes.data(), sizeof(header));

    if (header.magic != static_cast<UInt32>(expectedType))
    {
        return AssetBlobError::BadMagic;
    }
    if (header.formatVersion != kAssetBlobFormatVersion)
    {
        return AssetBlobError::BadVersion;
    }
    if (header.headerSize != sizeof(AssetBlobHeader))
    {
        return AssetBlobError::BadHeaderSize;
    }
    if (header.totalSize != bytes.size())
    {
        return AssetBlobError::SizeMismatch;
    }

    const UInt64 total = header.totalSize;
    const UInt64 tablesBegin = sizeof(AssetBlobHeader);
    if (!isBlobAligned(header.dependencyOffset) ||
        !isRangeInside(header.dependencyOffset, UInt64{ header.dependencyCount } * sizeof(AssetId), tablesBegin, total))
    {
        return AssetBlobError::BadDependencyTable;
    }
    if (!isBlobAligned(header.chunkTableOffset) ||
        !isRangeInside(
            header.chunkTableOffset, UInt64{ header.chunkCount } * sizeof(AssetBlobChunk), tablesBegin, total
        ))
    {
        return AssetBlobError::BadChunkTable;
    }

    const AssetBlobChunk* const chunks =
        reinterpret_cast<const AssetBlobChunk*>(bytes.data() + header.chunkTableOffset);
    for (UInt32 i = 0u; i < header.chunkCount; ++i)
    {
        const AssetBlobChunk& chunk = chunks[i];
        if (!isBlobAligned(chunk.offset) || !isRangeInside(chunk.offset, chunk.storedSize, tablesBegin, total))
        {
            return AssetBlobError::BadChunkRange;
        }

        const bool isStoredRaw = chunk.compression == ChunkCompression::None && chunk.storedSize == chunk.rawSize;
        if (!isStoredRaw && chunk.compression != ChunkCompression::Zstd)
        {
            return AssetBlobError::BadCompression;
        }
    }

    outView.m_bytes = bytes;
    outView.m_header = header;
    return AssetBlobError::None;
}

}   // namespace gp::asset
