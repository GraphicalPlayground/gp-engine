// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::asset
{

/// @brief One row of the `ManifestEntries` chunk: an asset id and where its cooked blob lives.
struct AssetManifestEntry
{
public:
    AssetId id{ kInvalidAssetId };          //<! Asset id.
    AssetType type{ AssetType::Unknown };   //<! Blob type, for a cheap sanity check before loading.
    UInt32 pathOffset{ 0u };                //<! Offset of the cooked URI in the `ManifestStrings` chunk.
    UInt32 pathLength{ 0u };                //<! Byte length of the cooked URI (no terminator).
    UInt32 reserved{ 0u };                  //<! Padding to 24 bytes; always 0.
};

static_assert(sizeof(AssetManifestEntry) == 24, "AssetManifestEntry must be 24 bytes.");
static_assert(std::is_trivially_copyable_v<AssetManifestEntry>);

/// @brief Loaded `GPMF` manifest: maps every cooked `AssetId` to its cooked blob URI.
/// @details Owns the manifest bytes; entries and paths are views into them. Lookups go through a hash map built
///          at load time.
class GP_ASSET_API AssetManifest
{
public:
    /// @brief Validates a manifest blob and takes ownership of it.
    /// @details On top of `validateAssetBlob`, checks that both chunks are present and uncompressed, that every
    ///          path lies inside the string pool and that no id appears twice.
    /// @param[in] bytes Whole manifest file (moved in).
    /// @return False if the blob is invalid; the manifest is then empty.
    [[nodiscard]] bool load(gp::Vector<UInt8> bytes) noexcept;

    /// @brief Finds the entry of an asset.
    /// @param[in] id Asset id.
    /// @return The entry, or nullptr if the manifest does not list it.
    [[nodiscard]] const AssetManifestEntry* find(const AssetId id) const noexcept;

    /// @brief Returns the cooked URI of an entry.
    /// @param[in] entry Entry from `find()` or `getEntries()`.
    /// @return View into the string pool.
    [[nodiscard]] gp::StringView getPath(const AssetManifestEntry& entry) const noexcept;

    /// @brief Returns every entry in file order.
    /// @return View of the entry table.
    [[nodiscard]] gp::ConstVectorView<AssetManifestEntry> getEntries() const noexcept;

private:
    void clear() noexcept;

    gp::Vector<UInt8> m_bytes{};
    gp::ConstVectorView<AssetManifestEntry> m_entries{};
    gp::ConstVectorView<UInt8> m_strings{};
    gp::Map<AssetId, UInt32> m_indexById{};
};

}   // namespace gp::asset
