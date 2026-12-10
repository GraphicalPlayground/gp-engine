// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "AssetBlobWriter.hpp"
#include "format/AssetBlobChunk.hpp"
#include "memory/Memory.hpp"

namespace gp::cooker
{

namespace
{

/// @brief Rounds a byte offset up to the blob alignment.
/// @param[in] value Offset.
/// @return The next multiple of `kAssetBlobAlignment`.
[[nodiscard]] constexpr UInt64 alignToBlob(const UInt64 value) noexcept
{
    return (value + asset::kAssetBlobAlignment - 1u) & ~(asset::kAssetBlobAlignment - 1u);
}

}   // namespace

AssetBlobWriter::AssetBlobWriter(
    const asset::AssetType type, const asset::AssetId id, const UInt64 sourceHash, const UInt32 cookerVersion
) noexcept
{
    m_header.magic = static_cast<UInt32>(type);
    m_header.assetId = id;
    m_header.sourceHash = sourceHash;
    m_header.cookerVersion = cookerVersion;
}

void AssetBlobWriter::addDependency(const asset::AssetId id) noexcept
{
    if (id != asset::kInvalidAssetId && !m_dependencies.contains(id))
    {
        m_dependencies.pushBack(id);
    }
}

void AssetBlobWriter::addChunk(const asset::ChunkType type, const gp::ConstVectorView<UInt8> bytes) noexcept
{
    const UInt64 payloadOffset = alignToBlob(m_payload.size());
    m_payload.resize(static_cast<gp::USize>(payloadOffset + bytes.size()), 0u);
    if (!bytes.isEmpty())
    {
        gp::memory::copyMemory(m_payload.data() + payloadOffset, bytes.data(), bytes.size());
    }
    m_chunks.pushBack(PendingChunk{ type, payloadOffset, bytes.size() });
}

gp::Vector<UInt8> AssetBlobWriter::finish() const noexcept
{
    const UInt64 dependencyOffset = sizeof(asset::AssetBlobHeader);
    const UInt64 chunkTableOffset = alignToBlob(dependencyOffset + m_dependencies.size() * sizeof(asset::AssetId));
    const UInt64 payloadBase = alignToBlob(chunkTableOffset + m_chunks.size() * sizeof(asset::AssetBlobChunk));
    const UInt64 totalSize = payloadBase + m_payload.size();

    gp::Vector<UInt8> blob{};
    blob.resize(static_cast<gp::USize>(totalSize), 0u);

    asset::AssetBlobHeader header = m_header;
    header.dependencyCount = static_cast<UInt32>(m_dependencies.size());
    header.dependencyOffset = static_cast<UInt32>(dependencyOffset);
    header.chunkCount = static_cast<UInt32>(m_chunks.size());
    header.chunkTableOffset = static_cast<UInt32>(chunkTableOffset);
    header.totalSize = totalSize;
    gp::memory::copyMemory(blob.data(), &header, sizeof(header));

    if (!m_dependencies.isEmpty())
    {
        gp::memory::copyMemory(
            blob.data() + dependencyOffset, m_dependencies.data(), m_dependencies.size() * sizeof(asset::AssetId)
        );
    }

    for (gp::USize i = 0u; i < m_chunks.size(); ++i)
    {
        asset::AssetBlobChunk entry{};
        entry.type = m_chunks[i].type;
        entry.compression = asset::ChunkCompression::None;
        entry.offset = payloadBase + m_chunks[i].payloadOffset;
        entry.storedSize = m_chunks[i].size;
        entry.rawSize = m_chunks[i].size;
        gp::memory::copyMemory(blob.data() + chunkTableOffset + i * sizeof(entry), &entry, sizeof(entry));
    }

    if (!m_payload.isEmpty())
    {
        gp::memory::copyMemory(blob.data() + payloadBase, m_payload.data(), m_payload.size());
    }
    return blob;
}

}   // namespace gp::cooker
