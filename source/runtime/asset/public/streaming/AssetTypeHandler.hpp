// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "CoreMinimal.hpp"
#include "format/AssetBlobValidation.hpp"

namespace gp::asset
{

/// @brief Function-pointer table registered per `AssetType` with `AssetStreamer`.
/// @details Keeps `gp::asset` decoupled from renderer and engine types: higher layers register stateless commit and
///          unload callbacks for `Mesh`, `Texture`, `Material`, and `Scene` blobs. Both callbacks are always invoked
///          on the thread calling `AssetStreamer::pump()`, `release()`, `evictUnused()`, or `shutdown()`.
struct AssetTypeHandler
{
public:
    /// @brief Commits a validated blob once all of its declared dependencies are `AssetState::Loaded`.
    /// @param[in] id Asset identifier.
    /// @param[in] view Validated read-only view over the whole cooked blob (valid only for this call).
    /// @param[out] outEstimatedBytes Receives the resident memory footprint charged against the streamer budget.
    ///                               If left at `0`, `AssetStreamer` charges `view.getHeader().totalSize`.
    /// @param[in] userData Opaque context pointer from `AssetTypeHandler::userData`.
    /// @return True if commit succeeded, false to transition the asset to `AssetState::Failed`.
    using LoadFn = bool (*)(AssetId id, const AssetBlobView& view, UInt64& outEstimatedBytes, void* userData);

    /// @brief Releases runtime resources owned by the handler when an asset is unloaded or evicted.
    /// @param[in] id Asset identifier.
    /// @param[in] userData Opaque context pointer from `AssetTypeHandler::userData`.
    using UnloadFn = void (*)(AssetId id, void* userData);

    AssetType type{ AssetType::Unknown };   //<! Blob type handled by this entry.
    LoadFn onLoad{ nullptr };               //<! Commit callback invoked once blob + dependencies are ready.
    UnloadFn onUnload{ nullptr };           //<! Unload callback invoked on release/eviction/shutdown.
    void* userData{ nullptr };              //<! Opaque context pointer forwarded to `onLoad` and `onUnload`.
};

}   // namespace gp::asset
