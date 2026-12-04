// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ManifestWriter.hpp"
#include "AssetBlobWriter.hpp"
#include "manifest/AssetManifest.hpp"
#include <algorithm>

namespace gp::cooker
{

bool ManifestWriter::add(const asset::AssetId id, const asset::AssetType type, const gp::StringView cookedUri) noexcept
{
    if (id == asset::kInvalidAssetId)
    {
        return false;
    }

    for (const Row& row: m_rows)
    {
        if (row.id == id)
        {
            return row.type == type && row.uri.view() == cookedUri;
        }
    }

    m_rows.pushBack(Row{ id, type, gp::String(cookedUri) });
    return true;
}

gp::Vector<UInt8> ManifestWriter::finish(const asset::AssetId manifestId, const UInt32 cookerVersion) const noexcept
{
    gp::Vector<const Row*> sorted{};
    sorted.reserve(m_rows.size());
    for (const Row& row: m_rows)
    {
        sorted.pushBack(&row);
    }
    std::sort(
        sorted.begin(),
        sorted.end(),
        [](const Row* const a, const Row* const b) -> bool
    {
        return a->id < b->id;
    }
    );

    gp::Vector<asset::AssetManifestEntry> entries{};
    gp::Vector<UInt8> strings{};
    entries.reserve(sorted.size());
    for (const Row* const row: sorted)
    {
        asset::AssetManifestEntry entry{};
        entry.id = row->id;
        entry.type = row->type;
        entry.pathOffset = static_cast<UInt32>(strings.size());
        entry.pathLength = static_cast<UInt32>(row->uri.size());
        entries.pushBack(entry);
        strings.append(reinterpret_cast<const UInt8*>(row->uri.data()), row->uri.size());
    }

    AssetBlobWriter writer(asset::AssetType::Manifest, manifestId, 0u, cookerVersion);
    writer.addChunkOf(asset::ChunkType::ManifestEntries, gp::ConstVectorView<asset::AssetManifestEntry>(entries));
    writer.addChunk(asset::ChunkType::ManifestStrings, strings);
    return writer.finish();
}

}   // namespace gp::cooker
