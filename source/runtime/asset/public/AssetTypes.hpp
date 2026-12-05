// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "platforms/base/system/PathTypes.hpp"

namespace gp::asset
{

/// @brief Stable 64-bit identity of a cooked asset: `XxHash64` of its normalized VFS URI (+ `#fragment`).
/// @details A plain integer so it is trivially stored in blobs, hashed in maps and compared. 0 is reserved as the
///          invalid id; `makeAssetId` never returns it for a valid URI.
using AssetId = UInt64;

/// @brief The reserved "no asset" id.
inline constexpr AssetId kInvalidAssetId = 0ull;

/// @brief Writes the canonical form of an asset URI.
/// @details The scheme is lowercased, `\` becomes `/`, `.` and `..` segments are collapsed, and leading separators
///          after the scheme are dropped (`VirtualFileSystem::parseUri`). The `#fragment` naming a sub-asset is kept
///          verbatim. The path keeps its case: it is case-sensitive on most platforms.
/// @param[in] uri Asset URI, such as `GAME://models\\..\\models/helmet.gltf#mesh_0`.
/// @param[out] outNormalized Receives the canonical URI, such as `game://models/helmet.gltf#mesh_0`.
/// @return False if the URI has no scheme, escapes its scheme root, or does not fit `PathBuffer`.
[[nodiscard]] GP_ASSET_API bool normalizeAssetUri(const gp::StringView uri, gp::PathBuffer& outNormalized) noexcept;

/// @brief Computes the `AssetId` of a URI (normalized first, so equivalent spellings share one id).
/// @param[in] uri Asset URI with an optional `#fragment`.
/// @return `XxHash64` (seed 0) of the normalized URI, or `kInvalidAssetId` if the URI is invalid.
[[nodiscard]] GP_ASSET_API AssetId makeAssetId(const gp::StringView uri) noexcept;

}   // namespace gp::asset
