// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetTypes.hpp"
#include "containers/maps/Map.hpp"
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerBase.hpp"
#include "CookPlatform.hpp"
#include "CoreMinimal.hpp"

namespace gp::thread
{

class JobSystem;

}   // namespace gp::thread

namespace gp::cooker
{

class DerivedDataCache;

/// @brief State shared by every cooker during one cook: target platform, DDC, optional job system, and the
///        `AssetId -> URI` table.
/// @details The id table guards the 64-bit hash identity: two different normalized URIs that hash to one id make
///          `registerAsset` fail, so a collision stops the cook instead of silently aliasing two assets.
/// @note Not thread-safe; asset registration and DDC lookup run on the calling thread, while individual cookers may
///       fan out heavy work onto `getJobSystem()`.
class GP_COOKER_BASE_API CookContext
{
public:
    /// @brief Creates a context.
    /// @param[in] platform Target platform.
    /// @param[in] derivedDataCache Cache to read and fill, or nullptr to always cook.
    /// @param[in] jobSystem Optional job system for parallel cooking, or nullptr for single-threaded cooking.
    explicit CookContext(
        const CookPlatform platform,
        DerivedDataCache* const derivedDataCache = nullptr,
        gp::thread::JobSystem* const jobSystem = nullptr
    ) noexcept;

    /// @brief Returns the target platform.
    /// @return The platform given at construction.
    [[nodiscard]] CookPlatform getPlatform() const noexcept;

    /// @brief Returns the derived data cache.
    /// @return The cache, or nullptr when caching is off.
    [[nodiscard]] DerivedDataCache* getDerivedDataCache() const noexcept;

    /// @brief Returns the job system available for parallel cooking.
    /// @return The job system, or nullptr when cooking runs single-threaded.
    [[nodiscard]] gp::thread::JobSystem* getJobSystem() const noexcept;

    /// @brief Computes the id of a URI and records it, failing on a hash collision.
    /// @param[in] uri Asset URI (with optional `#fragment`).
    /// @return The id, or `kInvalidAssetId` if the URI is invalid or collides with another registered URI.
    [[nodiscard]] asset::AssetId registerAsset(const gp::StringView uri) noexcept;

    /// @brief Returns the normalized URI registered for an id.
    /// @param[in] id Asset id.
    /// @return The URI, or an empty view if the id was never registered.
    [[nodiscard]] gp::StringView findAssetUri(const asset::AssetId id) const noexcept;

    /// @brief Computes the DDC key hash written to `AssetBlobHeader::sourceHash`.
    /// @details `XxHash64` over the platform, the settings bytes and the source bytes, in that order, so changing
    ///          any of the three invalidates the cached blob.
    /// @param[in] sourceBytes Authoring source content (or a hash of it).
    /// @param[in] settingsBytes Cook settings that change the output.
    /// @return The key hash.
    [[nodiscard]] UInt64 makeSourceHash(
        const gp::ConstVectorView<UInt8> sourceBytes, const gp::ConstVectorView<UInt8> settingsBytes
    ) const noexcept;

private:
    CookPlatform m_platform{ CookPlatform::DesktopBC };
    DerivedDataCache* m_derivedDataCache{ nullptr };
    gp::thread::JobSystem* m_jobSystem{ nullptr };
    gp::Map<asset::AssetId, gp::String> m_urisById{};
};

}   // namespace gp::cooker
