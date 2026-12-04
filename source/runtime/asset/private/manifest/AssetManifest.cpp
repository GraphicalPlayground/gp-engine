// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "manifest/AssetManifest.hpp"
#include "format/AssetBlobValidation.hpp"
#include <utility>

namespace gp::asset
{

bool AssetManifest::load(gp::Vector<UInt8> bytes) noexcept
{
    clear();
    m_bytes = std::move(bytes);

    AssetBlobView blob{};
    if (validateAssetBlob(m_bytes, AssetType::Manifest, blob) != AssetBlobError::None)
    {
        clear();
        return false;
    }

    gp::ConstVectorView<AssetManifestEntry> entries{};
    const AssetBlobChunk* const entryChunk = blob.findChunk(ChunkType::ManifestEntries);
    const AssetBlobChunk* const stringChunk = blob.findChunk(ChunkType::ManifestStrings);
    if (entryChunk == nullptr || stringChunk == nullptr || entryChunk->compression != ChunkCompression::None ||
        stringChunk->compression != ChunkCompression::None || !viewChunkAs(blob.getChunkBytes(*entryChunk), entries))
    {
        clear();
        return false;
    }

    m_entries = entries;
    m_strings = blob.getChunkBytes(*stringChunk);
    for (UInt32 i = 0u; i < static_cast<UInt32>(m_entries.size()); ++i)
    {
        const AssetManifestEntry& entry = m_entries[i];
        const bool isPathInside =
            entry.pathOffset <= m_strings.size() && entry.pathLength <= m_strings.size() - entry.pathOffset;
        if (entry.id == kInvalidAssetId || !isPathInside || m_indexById.contains(entry.id))
        {
            clear();
            return false;
        }
        m_indexById.insert(entry.id, i);
    }
    return true;
}

const AssetManifestEntry* AssetManifest::find(const AssetId id) const noexcept
{
    const UInt32* const index = m_indexById.findPtr(id);
    return index != nullptr ? &m_entries[*index] : nullptr;
}

gp::StringView AssetManifest::getPath(const AssetManifestEntry& entry) const noexcept
{
    return gp::StringView(reinterpret_cast<const char*>(m_strings.data() + entry.pathOffset), entry.pathLength);
}

gp::ConstVectorView<AssetManifestEntry> AssetManifest::getEntries() const noexcept
{
    return m_entries;
}

void AssetManifest::clear() noexcept
{
    m_bytes.clear();
    m_entries = {};
    m_strings = {};
    m_indexById.clear();
}

}   // namespace gp::asset
