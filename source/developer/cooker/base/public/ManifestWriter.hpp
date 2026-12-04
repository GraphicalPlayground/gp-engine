// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CookerBase.hpp"
#include "CoreMinimal.hpp"

namespace gp::cooker
{

/// @brief Collects `AssetId -> cooked URI` rows and serializes them as a `GPMF` manifest blob.
/// @details Rows are sorted by id in `finish()`, so the same cook always produces the same bytes. The runtime side
///          is `asset::AssetManifest`.
class GP_COOKER_BASE_API ManifestWriter
{
public:
    /// @brief Adds or confirms a row.
    /// @param[in] id Asset id (not `kInvalidAssetId`).
    /// @param[in] type Asset type.
    /// @param[in] cookedUri URI of the cooked blob.
    /// @return False if the id is invalid or already listed with another type or URI.
    [[nodiscard]] bool
        add(const asset::AssetId id, const asset::AssetType type, const gp::StringView cookedUri) noexcept;

    /// @brief Serializes the manifest.
    /// @param[in] manifestId Id written in the blob header.
    /// @param[in] cookerVersion Cooker version written in the blob header.
    /// @return The whole `GPMF` file.
    [[nodiscard]] gp::Vector<UInt8> finish(const asset::AssetId manifestId, const UInt32 cookerVersion) const noexcept;

private:
    struct Row
    {
        asset::AssetId id{ asset::kInvalidAssetId };
        asset::AssetType type{ asset::AssetType::Unknown };
        gp::String uri{};
    };

    gp::Vector<Row> m_rows{};
};

}   // namespace gp::cooker
