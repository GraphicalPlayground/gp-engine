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
#include "geometry/ClusterPage.hpp"
#include "io/AssetIOThread.hpp"
#include "manifest/AssetManifest.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "resources/GpuUploader.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "streaming/AssetStreamer.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/jobs/JobSystemForward.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"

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

/// @brief Per-frame telemetry snapshot for the asynchronous asset streaming pipeline.
struct RenderAssetStreamingStats
{
public:
    UInt32 unloadedCount{ 0u };          //<! Manifest assets not yet requested or unloaded.
    UInt32 loadingCount{ 0u };           //<! Assets currently reading from disk or waiting on dependencies.
    UInt32 loadedCount{ 0u };            //<! Assets committed by their type handler.
    UInt32 failedCount{ 0u };            //<! Assets that failed I/O, validation, dependency, or upload.
    UInt64 lastFrameUploadBytes{ 0u };   //<! Bytes dispatched by `GpuUploader::flushFrame()` on the last update.
    UInt64 peakFrameUploadBytes{ 0u };   //<! High-water mark of bytes dispatched in a single frame.
    UInt64 uploadBudgetBytes{ 0u };      //<! Active per-frame GPU upload budget in bytes (`r.Upload.BudgetMB`).
    UInt32 pendingUploadCount{ 0u };     //<! Queued GPU sub-uploads waiting for future frames' budgets.
    UInt32 inFlightUploadCount{ 0u };    //<! Dispatched GPU sub-uploads awaiting `kMaxFramesInFlight` retirement.
    UInt64 residentBytes{ 0u };          //<! Total resident bytes tracked by `AssetStreamer`.
    UInt64 pageIoReadCount{ 0u };        //<! Total ranged I/O requests submitted for streaming cluster pages.
    UInt64 pageIoBytesRead{ 0u };        //<! Total stored/compressed bytes read from storage for streaming pages.
    UInt64 pageDecodedBytes{ 0u };       //<! Total uncompressed cluster page bytes decoded from those reads.
    UInt64 pageFetchedCount{ 0u };       //<! Total streaming cluster pages completed and validated.
    UInt64 pageCoalescedCount{ 0u };     //<! Total streaming pages served inside coalesced multi-page reads.
};

/// @brief Turns cooked asset ids into renderer resources asynchronously via `AssetStreamer` + `GpuUploader`.
/// @details The glue between the `asset` formats and the renderer (the renderer never sees an asset id).
///          `getMesh`, `getTexture`, and `getMaterial` return live placeholder handles immediately so entities can
///          spawn on frame 0 and draw using fallbacks while blobs stream from `AssetIOThread` and upload through
///          `GpuUploader` within the per-frame `r.Upload.BudgetMB` budget. Handles promote in place once their GPU
///          upload frame retires (and textures refine progressively mip-tail-first).
/// @note Main thread only. Call `update()` once per frame. Resources live until `releaseAll` or destruction.
class GP_ENGINE_API RenderAssetBridge final
{
public:
    /// @brief Creates a bridge uploading through `resources`.
    /// @param[in] resources Renderer resources; null makes every lookup return an invalid handle (no GPU).
    /// @param[in] jobSystem Optional `JobSystem` forwarded to `AssetIOThread` for zstd decode completions.
    explicit RenderAssetBridge(
        renderer::GpuResourceManager* const resources, gp::thread::JobSystem* const jobSystem = nullptr
    ) noexcept;

    /// @brief Releases every resource the bridge created and shuts down the async I/O thread.
    ~RenderAssetBridge() noexcept;

    RenderAssetBridge(const RenderAssetBridge&) = delete;
    RenderAssetBridge& operator=(const RenderAssetBridge&) = delete;

    /// @brief Reads the manifest that maps ids to cooked blob URIs and starts the async streaming pipeline.
    /// @param[in] uri VFS URI of a manifest blob.
    /// @return False if it is missing or invalid.
    [[nodiscard]] bool loadManifest(const gp::StringView uri) noexcept;

    /// @brief Reads and validates one cooked blob, blocking the caller (used for `GPSC` scene instantiation).
    /// @param[in] id Asset id.
    /// @param[in] type Expected asset type.
    /// @param[out] outBytes Receives the file; `outView` points into it.
    /// @param[out] outView Receives the validated blob view.
    /// @return False if the id is not in the manifest or the blob is missing or invalid.
    [[nodiscard]] bool loadBlocking(
        const asset::AssetId id, const asset::AssetType type, gp::Vector<UInt8>& outBytes, asset::AssetBlobView& outView
    ) const noexcept;

    /// @brief Advances async streaming for one frame: pumps `AssetStreamer`, flushes `GpuUploader` within budget,
    ///        retires completed uploads, and refreshes `RenderAssetStreamingStats`.
    void update() noexcept;

    /// @brief Returns a live mesh handle immediately (resolving to the empty mesh until streamed and retired).
    /// @param[in] id Mesh asset id.
    /// @return Stable mesh handle, or invalid when `resources == nullptr` or `id == kInvalidAssetId`.
    [[nodiscard]] renderer::MeshHandle getMesh(const asset::AssetId id) noexcept;

    /// @brief Returns a live texture handle immediately (resolving to fallbacks until its mip tail retires).
    /// @param[in] id Texture asset id (`kInvalidAssetId` gives an invalid handle, so the renderer fallback).
    /// @return Stable texture handle, or invalid when `resources == nullptr` or `id == kInvalidAssetId`.
    [[nodiscard]] renderer::TextureHandle getTexture(const asset::AssetId id) noexcept;

    /// @brief Returns a live material handle immediately (resolving to default material until its blob loads).
    /// @param[in] id Material asset id.
    /// @return Stable material handle, or invalid when `resources == nullptr` or `id == kInvalidAssetId`.
    [[nodiscard]] renderer::MaterialHandle getMaterial(const asset::AssetId id) noexcept;

    /// @brief Returns the latest per-state asset counts and GPU upload telemetry snapshot.
    /// @return Current streaming statistics.
    [[nodiscard]] const RenderAssetStreamingStats& getStreamingStats() const noexcept;

    /// @brief Returns the virtual geometry page streaming manager, or `nullptr` when running without a GPU.
    /// @return Pointer to the active `PageStreamingManager`.
    [[nodiscard]] renderer::PageStreamingManager* getPageStreamingManager() const noexcept;

    /// @brief Releases every resource the bridge created, shuts down streaming, and forgets all cached handles.
    void releaseAll() noexcept;

private:
    /// @brief Metadata retained per streamed mesh so `onPageFetchRequested` can issue ranged `AssetIOThread` reads.
    struct PagedMeshRecord
    {
        asset::AssetId assetId{ asset::kInvalidAssetId };
        gp::String blobUri{};
        renderer::VirtualPageRange pageRange{};
        UInt64 chunkFileOffset{ 0u };
        UInt64 chunkStoredSize{ 0u };
        UInt64 chunkRawSize{ 0u };
        asset::ChunkCompression chunkCompression{ asset::ChunkCompression::None };
        UInt32 pagesByteOffset{ 0u };
        gp::Vector<rendercore::ClusterPageDirectoryEntry> directory{};
    };

    /// @brief One page inside a ranged (possibly coalesced) `AssetIOThread` page read.
    struct PageBatchFetchEntry
    {
        UInt32 virtualPageId{ rendercore::kInvalidVirtualPageId };
        UInt32 sliceOffset{ 0u };
        rendercore::ClusterPageDirectoryEntry directoryEntry{};
    };

    /// @brief Heap-allocated context passed through `AssetIORequest::userData` for one in-flight page read batch.
    struct PageBatchFetchContext
    {
        RenderAssetBridge* bridge{ nullptr };
        UInt64 ioBytesRead{ 0u };
        bool alreadyDecompressed{ false };
        gp::Vector<PageBatchFetchEntry> pages{};
    };

    static bool onMeshLoaded(
        asset::AssetId id, const asset::AssetBlobView& view, UInt64& outEstimatedBytes, void* userData
    ) noexcept;
    static bool onTextureLoaded(
        asset::AssetId id, const asset::AssetBlobView& view, UInt64& outEstimatedBytes, void* userData
    ) noexcept;
    static bool onMaterialLoaded(
        asset::AssetId id, const asset::AssetBlobView& view, UInt64& outEstimatedBytes, void* userData
    ) noexcept;
    static void onMeshUploadRetired(renderer::UploadTicket ticket, void* userData) noexcept;
    static void
        onPageFetchBatchRequested(gp::ConstVectorView<renderer::PageFetchRequest> requests, void* userData) noexcept;
    static void onPageReadComplete(asset::AssetIOResult&& result, void* userData) noexcept;

    void refreshStats(UInt64 lastFrameUploadBytes) noexcept;

private:
    renderer::GpuResourceManager* m_resources{ nullptr };
    gp::thread::JobSystem* m_jobSystem{ nullptr };
    asset::AssetManifest m_manifest{};
    asset::AssetIOThread m_ioThread{};
    asset::AssetStreamer m_streamer{};
    gp::UniquePtr<renderer::GpuUploader> m_uploader{};
    gp::UniquePtr<renderer::PageStreamingManager> m_pageStreamer{};
    gp::Map<asset::AssetId, renderer::MeshHandle> m_meshes{};
    gp::Map<asset::AssetId, renderer::TextureHandle> m_textures{};
    gp::Map<asset::AssetId, renderer::MaterialHandle> m_materials{};
    gp::Map<renderer::UploadTicket, renderer::MeshHandle> m_pendingMeshUploads{};
    gp::Map<UInt32, PagedMeshRecord> m_pagedMeshes{};
    UInt32 m_nextPagedMeshId{ 1u };
    gp::thread::Atomic<UInt64> m_pageIoReadCount{ 0u };
    gp::thread::Atomic<UInt64> m_pageIoBytesRead{ 0u };
    gp::thread::Atomic<UInt64> m_pageDecodedBytes{ 0u };
    gp::thread::Atomic<UInt64> m_pageFetchedCount{ 0u };
    gp::thread::Atomic<UInt64> m_pageCoalescedCount{ 0u };
    RenderAssetStreamingStats m_stats{};
};

}   // namespace gp::engine
