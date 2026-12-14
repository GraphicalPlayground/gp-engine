// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "CoreMinimal.hpp"
#include "io/AssetIORequest.hpp"
#include "streaming/AssetTypeHandler.hpp"
#include "threading/sync/Mutex.hpp"

namespace gp::asset
{

class AssetIOThread;
class AssetManifest;

/// @brief Snapshot of `AssetStreamer` per-state counts and resident memory usage.
struct AssetStreamerStats
{
public:
    UInt32 unloadedCount{ 0u };       //<! Manifest assets not currently tracked (or unloaded).
    UInt32 loadingCount{ 0u };        //<! Assets currently in `AssetState::Loading`.
    UInt32 loadedCount{ 0u };         //<! Assets currently in `AssetState::Loaded`.
    UInt32 failedCount{ 0u };         //<! Assets currently in `AssetState::Failed`.
    UInt64 residentBytes{ 0u };       //<! Sum of resident bytes across all `Loaded` assets.
    UInt64 memoryBudgetBytes{ 0u };   //<! Configured soft memory budget in bytes.
};

/// @brief Configuration for `AssetStreamer::initialize`.
struct AssetStreamerDesc
{
public:
    /// @brief Running `AssetIOThread` used for asynchronous positional blob reads (non-null).
    AssetIOThread* ioThread{ nullptr };

    /// @brief Loaded `AssetManifest` mapping `AssetId` to cooked blob URIs (non-null).
    const AssetManifest* manifest{ nullptr };

    /// @brief Soft resident memory budget in bytes for caching unreferenced `Loaded` assets.
    /// @details When `0` (default), `Loaded` assets unload immediately when their refcount drops to `0`.
    ///          When non-zero, unreferenced `Loaded` assets stay cached until `residentBytes > memoryBudgetBytes`,
    ///          at which point least-recently-used unreferenced assets are evicted.
    UInt64 memoryBudgetBytes{ 0u };
};

/// @brief Asynchronous dependency-resolving asset streamer with refcounting, per-type handlers, and memory budgeting.
/// @details Tracks each requested `AssetId` through `Unloaded -> Loading -> Loaded | Failed`. Blobs are read
///          asynchronously in two positional stages via `AssetIOThread` (64-byte header, then remaining body),
///          validated via `validateAssetBlob`, and held until every declared dependency in the blob's dependency table
///          reaches `Loaded`. Any dependency failure propagates immediately to all waiting dependents. Dropping an
///          asset's refcount to `0` while `Loading` cancels its in-flight I/O and cascades release to its dependencies.
/// @note Main-thread driven: `request`, `release`, `pump`, `evictUnused`, and `shutdown` must be called from one
///       owning thread. Only `AssetIOThread` completion delivery touches the internal completion queue under lock.
class GP_ASSET_API AssetStreamer final
{
private:
    /// @brief Internal I/O stage for a loading asset record.
    enum class IoStage : UInt8
    {
        None = 0u,
        ReadingHeader,
        ReadingBody,
        BlobReady
    };

    /// @brief Per-asset runtime record owned by `AssetStreamer`.
    struct AssetRecord;

    /// @brief Raw I/O completion queued by `AssetIOThread` / `JobSystem` and drained on `pump()`.
    struct QueuedCompletion
    {
        AssetIOResult ioResult{};
    };

public:
    /// @brief Constructs an uninitialized `AssetStreamer`.
    [[nodiscard]] AssetStreamer() noexcept = default;

    /// @brief Destructor. Calls `shutdown()` if initialized.
    ~AssetStreamer() noexcept;

    AssetStreamer(const AssetStreamer&) = delete;
    AssetStreamer& operator=(const AssetStreamer&) = delete;
    AssetStreamer(AssetStreamer&&) = delete;
    AssetStreamer& operator=(AssetStreamer&&) = delete;

public:
    /// @brief Initializes the streamer with an active `AssetIOThread` and loaded `AssetManifest`.
    /// @param[in] desc Streamer configuration (must provide non-null `ioThread` and `manifest`).
    /// @return True on success, false if arguments are invalid or already initialized.
    [[nodiscard]] bool initialize(const AssetStreamerDesc& desc) noexcept;

    /// @brief Cancels all in-flight reads, unloads all resident assets, and resets streamer state.
    /// @note Safe to call multiple times; no-op when uninitialized.
    void shutdown() noexcept;

    /// @brief Checks whether the streamer is initialized.
    /// @return True if initialized, false otherwise.
    [[nodiscard]] bool isInitialized() const noexcept;

    /// @brief Registers or replaces the commit/unload handler for `handler.type`.
    /// @param[in] handler Handler table entry (`handler.type` must not be `AssetType::Unknown`).
    /// @return True if registered, false if `handler.type == AssetType::Unknown`.
    bool registerHandler(const AssetTypeHandler& handler) noexcept;

    /// @brief Acquires a reference to `id`, starting an asynchronous load if not already `Loading` or `Loaded`.
    /// @param[in] id Asset identifier to load or retain.
    /// @param[in] priority Priority band used if I/O needs to be submitted.
    /// @return Current `AssetState` of `id` after acquiring the reference (`Loading`, `Loaded`, or `Failed`).
    AssetState request(AssetId id, StreamPriority priority = StreamPriority::Normal) noexcept;

    /// @brief Releases one reference to `id`.
    /// @details If `refCount` reaches `0`:
    ///          - While `Loading`: cancels active I/O, releases acquired dependencies, and transitions to `Unloaded`.
    ///          - While `Failed`: releases acquired dependencies and transitions to `Unloaded`.
    ///          - While `Loaded`: unloads immediately if `memoryBudgetBytes == 0`, otherwise marks eligible for LRU
    ///            eviction and enforces the memory budget.
    /// @param[in] id Asset identifier to release.
    void release(AssetId id) noexcept;

    /// @brief Drains completed I/O results from `AssetIOThread`, advances dependency closures, commits ready assets,
    ///        and enforces the memory budget.
    /// @return Number of I/O completions processed during this pump call.
    UInt32 pump() noexcept;

    /// @brief Queries the current lifecycle state of `id`.
    /// @param[in] id Asset identifier.
    /// @return Current `AssetState` (`AssetState::Unloaded` if untracked).
    [[nodiscard]] AssetState getState(AssetId id) const noexcept;

    /// @brief Queries the current reference count of `id` (external callers plus dependent assets).
    /// @param[in] id Asset identifier.
    /// @return Reference count, or `0` if untracked.
    [[nodiscard]] UInt32 getRefCount(AssetId id) const noexcept;

    /// @brief Returns total resident bytes across all currently `Loaded` assets.
    /// @return Resident memory footprint in bytes.
    [[nodiscard]] UInt64 getResidentBytes() const noexcept;

    /// @brief Returns the configured memory budget in bytes (`0` means immediate unload on refcount 0).
    /// @return Memory budget in bytes.
    [[nodiscard]] UInt64 getMemoryBudgetBytes() const noexcept;

    /// @brief Updates the memory budget and immediately evicts unreferenced `Loaded` assets if over budget.
    /// @param[in] budgetBytes New soft budget in bytes (`0` unloads all unreferenced `Loaded` assets).
    void setMemoryBudgetBytes(UInt64 budgetBytes) noexcept;

    /// @brief Unloads all `Loaded` assets whose refcount is currently `0` (cascading to newly unreferenced
    ///        dependencies).
    void evictUnused() noexcept;

    /// @brief Returns a snapshot of per-state asset counts and resident memory usage.
    /// @return Current streamer statistics.
    [[nodiscard]] AssetStreamerStats getStats() const noexcept;

private:
    /// @brief Thread-safe completion callback handed to `AssetIOThread::submit`.
    /// @param[in] result Completed I/O result.
    /// @param[in] userData Pointer to owning `AssetStreamer`.
    static void onIoCompleteStatic(AssetIOResult&& result, void* userData) noexcept;

    /// @brief Finds an existing record by `AssetId`, or returns `nullptr`.
    [[nodiscard]] AssetRecord* findRecord(AssetId id) const noexcept;

    /// @brief Finds a registered `AssetTypeHandler` for `type`, or returns `nullptr`.
    [[nodiscard]] const AssetTypeHandler* findHandler(AssetType type) const noexcept;

    /// @brief Removes and deletes `record` from the internal tables.
    void destroyRecord(AssetId id) noexcept;

    /// @brief Submits Stage 1 (64-byte header) positional read for `record`.
    void submitHeaderRead(AssetRecord& record) noexcept;

    /// @brief Submits Stage 2 (body after header) positional read for `record`.
    void submitBodyRead(AssetRecord& record, UInt64 bodySize) noexcept;

    /// @brief Processes one drained I/O completion on the `pump()` thread.
    void processCompletion(AssetIOResult&& ioResult) noexcept;

    /// @brief Handles Stage 1 header completion and dispatches Stage 2 body read (or validates single-header blob).
    void handleHeaderRead(AssetRecord& record, AssetIOResult&& ioResult) noexcept;

    /// @brief Handles Stage 2 body completion, validates blob, and acquires dependency closure.
    void handleBodyRead(AssetRecord& record, AssetIOResult&& ioResult) noexcept;

    /// @brief Validates `record.blobBytes`, discovers dependencies, and either commits or waits.
    void finalizeBlobAndAcquireDeps(AssetRecord& record) noexcept;

    /// @brief Checks whether adding dependency edge `fromId -> targetId` would create a cycle.
    [[nodiscard]] bool wouldCreateCycle(AssetId fromId, AssetId targetId) const noexcept;

    /// @brief Attempts to commit `record` via its `AssetTypeHandler` if its blob and all dependencies are ready.
    void tryCommit(AssetRecord& record) noexcept;

    /// @brief Notifies all waiting dependents that `loadedId` reached `AssetState::Loaded`.
    void notifyDependentsLoaded(AssetId loadedId) noexcept;

    /// @brief Transitions `record` to `AssetState::Failed` and propagates failure to all waiting dependents.
    void markFailedAndPropagate(AssetRecord& record) noexcept;

    /// @brief Removes `dependentId` from `depId`'s dependents list and decrements `depId`'s refcount.
    void detachAndReleaseDependencies(AssetRecord& record) noexcept;

    /// @brief Unloads a `Loaded` record, calls its `onUnload` handler, updates resident bytes, and releases deps.
    void unloadLoadedRecord(AssetRecord& record) noexcept;

    /// @brief Evicts least-recently-used unreferenced `Loaded` assets until `m_residentBytes <= m_memoryBudgetBytes`.
    void evictToBudget() noexcept;

private:
    AssetIOThread* m_ioThread{ nullptr };
    const AssetManifest* m_manifest{ nullptr };
    gp::Vector<AssetTypeHandler> m_handlers{};
    gp::Vector<AssetRecord*> m_recordList{};
    gp::Map<AssetId, USize> m_recordIndexById{};
    gp::thread::Mutex m_completionMutex{};
    gp::Vector<QueuedCompletion> m_completedQueue{};
    UInt64 m_memoryBudgetBytes{ 0u };
    UInt64 m_residentBytes{ 0u };
    UInt64 m_accessClock{ 1u };
    bool m_isInitialized{ false };
};

}   // namespace gp::asset
