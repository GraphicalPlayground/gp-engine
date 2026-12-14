// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerBase.hpp"
#include "CoreMinimal.hpp"
#include "platforms/base/system/PathTypes.hpp"

namespace gp::cooker
{

/// @brief Default VFS root of cooked blobs.
inline constexpr gp::StringView kDefaultDerivedDataRoot = "cache://cooked";

/// @brief Derived data cache: cooked blobs stored as `<root>/<assetId:016x>.<ext>` in the VFS.
/// @details An entry is a hit only when its blob validates and its header matches the requested key: `sourceHash`
///          (source bytes + cook settings + platform, see `CookContext::makeSourceHash`), `cookerVersion` and the
///          container `formatVersion` (checked by validation). Anything else is a miss and the caller re-cooks.
class GP_COOKER_BASE_API DerivedDataCache
{
public:
    /// @brief Creates a cache rooted at a writable VFS directory.
    /// @param[in] rootUri Directory URI, such as `cache://cooked`.
    explicit DerivedDataCache(const gp::StringView rootUri = kDefaultDerivedDataRoot) noexcept;

    /// @brief Builds the URI of an asset's cooked blob.
    /// @param[in] id Asset id.
    /// @param[in] type Asset type; its 4CC, lowercased, is the file extension (`.gpms`, `.gptx`, ...).
    /// @return URI such as `cache://cooked/ab0c68ba02cfda99.gpms`.
    [[nodiscard]] gp::PathBuffer makeBlobUri(const asset::AssetId id, const asset::AssetType type) const noexcept;

    /// @brief Loads a cached blob when it is valid and up to date.
    /// @param[in] id Asset id.
    /// @param[in] type Asset type.
    /// @param[in] sourceHash Expected `AssetBlobHeader::sourceHash`.
    /// @param[in] cookerVersion Expected `AssetBlobHeader::cookerVersion`.
    /// @param[out] outBlob Receives the blob on a hit; cleared on a miss.
    /// @return True on a hit.
    [[nodiscard]] bool tryLoad(
        const asset::AssetId id,
        const asset::AssetType type,
        const UInt64 sourceHash,
        const UInt32 cookerVersion,
        gp::Vector<UInt8>& outBlob
    ) const noexcept;

    /// @brief Writes a blob atomically at the URI derived from its header's asset id.
    /// @param[in] type Expected asset type; the blob's magic must match it.
    /// @param[in] blob Blob produced by `AssetBlobWriter`.
    /// @return False if the blob is not a valid blob of that type, or the write failed.
    [[nodiscard]] bool store(const asset::AssetType type, const gp::ConstVectorView<UInt8> blob) const noexcept;

private:
    gp::PathBuffer m_rootUri{};
};

}   // namespace gp::cooker
