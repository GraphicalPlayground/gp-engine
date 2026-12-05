// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "EngineForward.hpp"
#include "format/AssetBlobValidation.hpp"
#include "manifest/AssetManifest.hpp"
#include "resources/RenderResourceHandles.hpp"

namespace gp::renderer
{
class GpuResourceManager;
}   // namespace gp::renderer

namespace gp::engine
{

/// @brief Where the editor writes the manifest of what it cooked, and where the standalone player reads it.
/// @note shortcut: one manifest in the cache, rewritten by each editor run; read it from a shipped package once
///       there is a packaging step.
inline constexpr gp::StringView kCookedManifestUri = "cache://cooked/game.gpmf";

/// @brief Turns cooked asset ids into renderer resources: reads the blob, builds the upload description, uploads.
/// @details The glue between the `asset` formats and the renderer (the renderer never sees an asset id). Each id is
///          uploaded once and its handle cached, so a mesh or texture shared by many entities or materials lives
///          on the GPU once. A missing or broken asset gives an invalid handle, which the renderer draws with its
///          fallback; the failure is logged.
/// @note Main thread only. Resources live until `releaseAll` or destruction.
class GP_ENGINE_API RenderAssetBridge final
{
public:
    /// @brief Creates a bridge uploading through `resources`.
    /// @param[in] resources Renderer resources; null makes every lookup return an invalid handle (no GPU).
    explicit RenderAssetBridge(renderer::GpuResourceManager* const resources) noexcept;

    /// @brief Releases every resource the bridge created.
    ~RenderAssetBridge() noexcept;

    RenderAssetBridge(const RenderAssetBridge&) = delete;
    RenderAssetBridge& operator=(const RenderAssetBridge&) = delete;

    /// @brief Reads the manifest that maps ids to cooked blob URIs.
    /// @param[in] uri VFS URI of a manifest blob.
    /// @return False if it is missing or invalid.
    [[nodiscard]] bool loadManifest(const gp::StringView uri) noexcept;

    /// @brief Reads and validates one cooked blob, blocking the caller.
    /// @note shortcut: a synchronous whole-file read; move it onto the asset streamer's async reads (AST-602) when
    ///       load hitches matter.
    /// @param[in] id Asset id.
    /// @param[in] type Expected asset type.
    /// @param[out] outBytes Receives the file; `outView` points into it.
    /// @param[out] outView Receives the validated blob view.
    /// @return False if the id is not in the manifest or the blob is missing or invalid.
    [[nodiscard]] bool loadBlocking(
        const asset::AssetId id, const asset::AssetType type, gp::Vector<UInt8>& outBytes, asset::AssetBlobView& outView
    ) const noexcept;

    /// @brief Returns the mesh of a cooked mesh asset, uploading it on first use.
    /// @param[in] id Mesh asset id.
    /// @return The mesh, or an invalid handle.
    [[nodiscard]] renderer::MeshHandle getMesh(const asset::AssetId id) noexcept;

    /// @brief Returns the texture of a cooked texture asset, uploading it on first use.
    /// @param[in] id Texture asset id (`kInvalidAssetId` gives an invalid handle, so the renderer fallback).
    /// @return The texture, or an invalid handle.
    [[nodiscard]] renderer::TextureHandle getTexture(const asset::AssetId id) noexcept;

    /// @brief Returns the material of a cooked material asset, uploading it and its textures on first use.
    /// @param[in] id Material asset id.
    /// @return The material, or an invalid handle (the default material).
    [[nodiscard]] renderer::MaterialHandle getMaterial(const asset::AssetId id) noexcept;

    /// @brief Releases every resource the bridge created and forgets them.
    void releaseAll() noexcept;

private:
    renderer::GpuResourceManager* m_resources{ nullptr };
    asset::AssetManifest m_manifest{};
    gp::Map<asset::AssetId, renderer::MeshHandle> m_meshes{};
    gp::Map<asset::AssetId, renderer::TextureHandle> m_textures{};
    gp::Map<asset::AssetId, renderer::MaterialHandle> m_materials{};
};

}   // namespace gp::engine
