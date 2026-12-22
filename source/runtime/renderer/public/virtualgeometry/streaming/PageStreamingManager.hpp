// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterPageFeedback.hpp"    // IWYU pragma: export
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // `BufferRef` needs the complete type.
#include "resources/GpuUploader.hpp"
#include "threading/sync/Mutex.hpp"
#include "transfer/RDGStagingReadback.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageDependencyTracker.hpp"
#include <cstddef>       // IWYU pragma: keep
#include <type_traits>   // IWYU pragma: keep

namespace gp::renderer
{

/// @brief Fetch attempts per page before `PageStreamingManager` stops retrying it (until the mesh is re-registered).
inline constexpr UInt32 kPageFetchMaxAttempts = 5u;

/// @brief Upper bound, in frames, of the exponential retry delay after a failed page fetch (`2^attempt`).
inline constexpr UInt32 kPageFetchMaxRetryDelayFrames = 64u;

/// @brief One missing page selected by `PageStreamingManager` for async ranged read + decode.
struct PageFetchRequest
{
public:
    UInt32 virtualPageId{ rendercore::kInvalidVirtualPageId };   ///< Target virtual page ID to stream.
    PageKey key{};                                               ///< Logical `(meshId, localPageIndex)`.
    UInt32 priority{ 0u };                                       ///< Request priority from GPU feedback.
};

/// @brief Callback invoked by `PageStreamingManager::update()` to schedule an async ranged read + decode (e.g.
///        `AssetIOThread` + `JobSystem` zstd decode) off the render thread.
/// @param[in] virtualPageId Target virtual page ID to stream.
/// @param[in] key Logical `(meshId, localPageIndex)` of the missing page.
/// @param[in] priority Request priority from GPU feedback.
/// @param[in] userData Opaque host context pointer.
using PageFetchFn = void (*)(UInt32 virtualPageId, PageKey key, UInt32 priority, void* userData);

/// @brief Batch callback invoked once per frame with all newly scheduled page fetches so the host can coalesce
///        adjacent ranged disk reads.
/// @param[in] requests Newly scheduled fetches for this frame (ordered by descending priority).
/// @param[in] userData Opaque host context pointer.
using PageFetchBatchFn = void (*)(gp::ConstVectorView<PageFetchRequest> requests, void* userData);

/// @brief Configuration for `PageStreamingManager`.
struct PageStreamingManagerDesc
{
public:
    GeometryPagePool* pagePool{ nullptr };   ///< Target fixed-slot GPU page pool + residency table (non-null).
    GpuUploader* uploader{ nullptr };        ///< Budgeted async GPU uploader (non-null).
    /// @brief Capacity of each GPU feedback ring slot in `PageFeedbackEntry` items. Resident cut pages are requested
    ///        every frame too, so keep it well above the pool's `maxPhysicalPages` plus burst misses on camera cuts.
    UInt32 maxRequestsPerFrame{ 4096u };
    UInt32 maxConcurrentFetches{ 64u };     ///< Maximum simultaneous in-flight async page fetches.
    PageFetchFn fetchCallback{ nullptr };   ///< Per-page async fetch callback (fallback when batch is null).
    PageFetchBatchFn fetchBatchCallback{
        nullptr
    };   ///< Optional batch fetch callback enabling adjacent read coalescing.
    void* fetchUserData{ nullptr };   ///< Opaque pointer passed to fetch callbacks.
};

/// @brief Runtime telemetry snapshot for `PageStreamingManager`.
struct PageStreamingStats
{
public:
    UInt64 frameIndex{ 0u };              ///< Current streaming frame counter.
    UInt32 pendingFetchCount{ 0u };       ///< Pages currently awaiting async I/O + decode completion.
    UInt32 pendingUploadCount{ 0u };      ///< Pages currently awaiting `GpuUploader` transfer retirement.
    UInt32 waitingInstallCount{ 0u };     ///< Decoded pages parked until their parent pages are resident.
    UInt32 abandonedPageCount{ 0u };      ///< Pages that failed `kPageFetchMaxAttempts` times (no more retries).
    UInt64 totalFetchFailures{ 0u };      ///< Cumulative failed fetches reported through `onFetchFailed`.
    UInt64 totalFeedbackRequests{ 0u };   ///< Cumulative feedback entries read back across all frames.
    UInt64 totalPagesStreamed{ 0u };      ///< Cumulative streaming pages promoted to `Resident`.
};

/// @brief Asynchronous virtual geometry page streaming feedback loop (`RND-1203`).
/// @details Coordinates the complete zero-hitch streaming cycle:
///          1. **GPU Feedback Ring (`rdg::kMaxFramesInFlight` slots):** GPU DAG traversal writes every page the cut
///             wants (resident or not, once per page thanks to the slot's dedup bitmask) into the active ring slot;
///             the render thread reads back the slot from `kMaxFramesInFlight` frames ago without stalling the GPU.
///          2. **LRU Refresh, Async Fetch & Decode:** Requested resident pages move to the LRU tail (so the cut is
///          never
///             evicted); missing pages are ordered by priority and passed to `fetchCallback` (wired to
///             `AssetIOThread` ranged reads + `JobSystem` zstd decode in `engine`).
///          3. **Budgeted Transfer Upload:** Worker threads push decoded page bytes via `submitDecodedPage(...)`. On
///             the render thread, `update()` allocates a slot in `GeometryPagePool` (triggering O(1) LRU eviction under
///             VRAM pressure), marks it `PendingUpload`, and enqueues it into `GpuUploader` (transfer queue).
///          4. **Residency Patching:** When `GpuUploader::advanceFrame()` retires the transfer, the completion callback
///             marks the page `Resident` and `syncResidencyTableToGpu()` patches the GPU residency table.
///          5. **Graceful Parent Fallback (GPU):** A group draws only once all its pages are resident; until then the
///             traversal draws the parent clusters (`ClusterDagTraverse.hlsl`), down to always-resident Root Page 0.
///
///          Robustness rules (enforced with `PageDependencyTracker` on the cooked dependency tables):
///          - **No leaked fetches:** every fetch ends in `submitDecodedPage` or `onFetchFailed`. A failure retries
///          after
///            `2^attempt` frames (at most `kPageFetchMaxRetryDelayFrames`) and gives up after `kPageFetchMaxAttempts`.
///          - **Install gate:** a decoded page is installed only once all its parent pages are resident; until then it
///            waits in a bounded list (`maxConcurrentFetches` entries) that is re-checked every frame.
///          - **Parents outlive children:** an allocated page pins its parent pages against LRU eviction
///            (`GeometryPagePool::addResidentDependent`), and requests give parents `priority + 1`.
///          - **Whole groups only:** a group split across pages reports loaded only while all its parts are resident.
class GP_RENDERER_API PageStreamingManager final
{
public:
    /// @brief Constructs the streaming manager and allocates the `kMaxFramesInFlight` GPU feedback ring buffers.
    /// @param[in] desc Streaming manager configuration.
    explicit PageStreamingManager(const PageStreamingManagerDesc& desc) noexcept;

    /// @brief Releases GPU feedback ring buffers and clears pending upload contexts.
    ~PageStreamingManager() noexcept;

    PageStreamingManager(const PageStreamingManager&) = delete;
    PageStreamingManager& operator=(const PageStreamingManager&) = delete;
    PageStreamingManager(PageStreamingManager&&) = delete;
    PageStreamingManager& operator=(PageStreamingManager&&) = delete;

    /// @brief Returns true if the page pool, uploader, and GPU feedback ring buffers are valid.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Registers a virtualized mesh's `pageCount` logical pages in `GeometryPagePool` and records their
    ///        `PageKey` mapping for feedback resolution.
    /// @param[in] meshId Owning mesh ID.
    /// @param[in] pageCount Total logical pages in the mesh (`>= 1`).
    /// @param[out] outRange Receives the allocated `VirtualPageRange`.
    /// @param[in] dependencies Cooked dependency tables (optional: none means no install gate or eviction pins).
    /// @return True on success; false if the pool is full or `dependencies` is malformed.
    [[nodiscard]] bool registerMesh(
        UInt32 meshId, UInt32 pageCount, VirtualPageRange& outRange, const PageDependencyDesc& dependencies = {}
    ) noexcept;

    /// @brief Unregisters a mesh's virtual pages, reclaiming all physical slots and canceling pending requests.
    /// @param[in,out] range Range returned by `registerMesh`; invalidated on return.
    void unregisterMesh(VirtualPageRange& range) noexcept;

    /// @brief Installs and pins a mesh's always-resident Root Page 0 directly into `GeometryPagePool` so graceful
    ///        fallback is immediately available from frame 0.
    /// @param[in] rootVirtualPageId Virtual page ID of Page 0 (`range.baseVirtualPageId`).
    /// @param[in] rootPageBytes Self-contained root page binary payload (`<= pageSlotBytes`).
    /// @return True on success.
    [[nodiscard]] bool installRootPage(UInt32 rootVirtualPageId, gp::ConstVectorView<UInt8> rootPageBytes) noexcept;

    /// @brief Returns the active frame's GPU feedback ring buffer for GPU DAG traversal writes.
    [[nodiscard]] rhi::resource::Buffer* getActiveFeedbackBuffer() const noexcept;

    /// @brief Returns the active ring slot index `[0 .. rdg::kMaxFramesInFlight - 1]`.
    [[nodiscard]] UInt32 getActiveFeedbackSlot() const noexcept;

    /// @brief Writes feedback entries into the active ring slot (used by CPU fallback evaluation or tests).
    /// @param[in] entries Missing-page feedback records to append to the active ring slot.
    /// @return True on success.
    [[nodiscard]] bool submitFeedbackEntries(gp::ConstVectorView<rendercore::PageFeedbackEntry> entries) noexcept;

    /// @brief Thread-safe completion hook called by async I/O + decode workers once a page's raw bytes are ready.
    /// @param[in] virtualPageId Target virtual page ID.
    /// @param[in] decodedBytes Decoded self-contained `ClusterPage` binary payload.
    void submitDecodedPage(UInt32 virtualPageId, gp::Vector<UInt8> decodedBytes) noexcept;

    /// @brief Thread-safe completion hook for a fetch that could not produce page bytes (I/O error, missing file,
    ///        rejected request). Queued with decoded pages and handled by the next `update()`.
    /// @details Every early return of the host `fetchCallback` path must end here, otherwise the page stays
    ///          "in flight" forever and is never requested again.
    /// @param[in] virtualPageId Virtual page ID passed to `fetchCallback`.
    void onFetchFailed(UInt32 virtualPageId) noexcept;

    /// @brief Reports whether every part of a cluster group is resident (group loaded bit).
    /// @param[in] baseVirtualPageId Mesh's `VirtualPageRange::baseVirtualPageId`.
    /// @param[in] groupIndex Group index in the mesh's `ClusterDag`.
    /// @return True iff all pages holding parts of the group are resident; false if unknown.
    [[nodiscard]] bool isGroupLoaded(UInt32 baseVirtualPageId, UInt32 groupIndex) const noexcept;

    /// @brief Marks the active feedback ring slot as having GPU-written feedback entries pending deferred readback.
    void markFeedbackSlotActive() noexcept;

    /// @brief Adds the pass copying the active feedback slot to host-readable memory, behind the passes writing it.
    /// @details `update()` then reads the slot without stalling once its frame has retired. A slot marked active
    ///          without this copy is read through a blocking lock instead.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @param[in] feedback Active slot buffer (`getActiveFeedbackBuffer()`) imported into the graph.
    void enqueueFeedbackReadback(gp::rdg::RDGBuilder& builder, gp::rdg::RDGBufferHandle feedback) noexcept;

    /// @brief Drives one frame of the async feedback loop on the render thread:
    ///        1. Reads back the completed feedback ring slot (`kMaxFramesInFlight` frames behind, zero stall).
    ///        2. Dispatches deduplicated missing-page fetches up to `maxConcurrentFetches`.
    ///        3. Allocates physical slots (with LRU eviction) and enqueues decoded pages into `GpuUploader`.
    ///        4. Optionally flushes and advances `GpuUploader`, then syncs dirty residency entries to GPU.
    /// @param[in] readbackImmediate True to read back the active slot immediately (useful in deterministic tests);
    ///                              false (default) defers readback by `rdg::kMaxFramesInFlight` frames for zero
    ///                              GPU stalls.
    /// @param[in] flushUploader True (default) to call `GpuUploader::flushFrame()` and `advanceFrame()`; pass false
    ///                          when the caller drives `GpuUploader` directly (e.g. `RenderAssetBridge::update`).
    void update(bool readbackImmediate = false, bool flushUploader = true) noexcept;

    /// @brief Returns current streaming telemetry counters.
    [[nodiscard]] PageStreamingStats getStats() const noexcept;

private:
    /// @brief Feedback slots: one is written while the last `kMaxFramesInFlight` are still in flight.
    static constexpr UInt32 kFeedbackSlotCount = rdg::kMaxFramesInFlight + 1u;

    /// @brief One GPU feedback ring buffer slot.
    struct FeedbackSlot
    {
        rhi::resource::BufferRef buffer{};
        rdg::RDGStagingReadback readback{};   ///< Host-readable copy of the header and entries.
        gp::Vector<rendercore::PageFeedbackEntry> cpuMirror{};
        bool hasPendingData{ false };
        bool hasCpuMirror{ false };
        bool hasStagingCopy{ false };   ///< `readback` holds this slot's data (`enqueueFeedbackReadback()` ran).
    };

    /// @brief One decoded page waiting in the thread-safe queue for render-thread GPU upload.
    struct DecodedPageItem
    {
        UInt32 virtualPageId{ rendercore::kInvalidVirtualPageId };
        gp::Vector<UInt8> bytes{};
        bool failed{ false };   ///< Set by `onFetchFailed`: no bytes, schedule a retry.
    };

    /// @brief Retry bookkeeping of a page whose fetch failed at least once.
    struct FetchRetryState
    {
        UInt64 retryFrame{ 0u };    ///< First frame a new fetch may be dispatched.
        UInt32 attempts{ 0u };      ///< Failed attempts so far.
        UInt32 priority{ 0u };      ///< Last requested priority, reused by the retry.
        bool hasGivenUp{ false };   ///< True after `kPageFetchMaxAttempts` failures.
    };

    /// @brief Tracking record for an in-flight `GpuUploader` transfer.
    struct InFlightPageUpload
    {
        UInt32 virtualPageId{ rendercore::kInvalidVirtualPageId };
        UInt32 byteSize{ 0u };
    };

    /// @brief Static trampoline invoked by `GpuUploader::advanceFrame()` when a page transfer retires.
    static void onUploadTicketComplete(UploadTicket ticket, void* userData) noexcept;

    /// @brief Returns the bytes of a feedback slot the CPU reads: the header and every entry, not the dedup mask.
    /// @return Byte count.
    [[nodiscard]] UInt32 getFeedbackReadbackBytes() const noexcept;

    /// @brief Reads back `slotIdx` from the GPU feedback ring and resets its header.
    /// @param[in] slotIdx Ring slot to read.
    /// @param[in] isImmediate True to read the slot buffer now, draining the GPU; false to read its staging copy.
    /// @param[out] outRequests Receives the feedback entries.
    void readFeedbackSlot(
        UInt32 slotIdx, bool isImmediate, gp::Vector<rendercore::PageFeedbackEntry>& outRequests
    ) noexcept;

    /// @brief Propagates request priorities to dependencies, refreshes LRU order, and dispatches fetches (new requests
    ///        and due retries) in descending priority up to `maxConcurrentFetches`.
    /// @param[in] requests This frame's feedback entries (may be empty: retries still run).
    void dispatchFetches(gp::ConstVectorView<rendercore::PageFeedbackEntry> requests) noexcept;

    /// @brief Moves worker results into the waiting list and turns failures into scheduled retries.
    void drainCompletedFetches() noexcept;

    /// @brief Installs every waiting page whose parent pages are resident; keeps the rest (bounded).
    void installWaitingPages() noexcept;

    /// @brief Allocates a slot (pinning the parents first), and enqueues the upload of one decoded page.
    /// @param[in] item Decoded page whose parent pages are resident.
    /// @param[in] key Logical page key.
    /// @return False if no slot could be freed or the uploader refused the transfer; the page stays waiting.
    [[nodiscard]] bool installPage(const DecodedPageItem& item, PageKey key) noexcept;

    /// @brief Undoes the dependency bookkeeping of a page leaving the pool (unpins parents, clears group bits).
    /// @param[in] virtualPageId Evicted or freed page.
    void releasePageDependencies(UInt32 virtualPageId) noexcept;

    /// @brief Records a failed fetch and schedules its retry, or gives up after `kPageFetchMaxAttempts`.
    /// @param[in] virtualPageId Page whose fetch failed.
    void handleFetchFailure(UInt32 virtualPageId) noexcept;

    /// @brief Reports whether `virtualPageId` is parked in the waiting list.
    [[nodiscard]] bool isPageWaiting(UInt32 virtualPageId) const noexcept;

    /// @brief Recycles a feedback ring slot: header to `{ 0, capacity, 0, dedupMaskWordCount }` and dedup mask to zero.
    /// @param[in] slotIdx Ring slot to reset.
    void resetFeedbackSlot(UInt32 slotIdx) noexcept;

    GeometryPagePool* m_pagePool{ nullptr };
    GpuUploader* m_uploader{ nullptr };
    UInt32 m_maxRequestsPerFrame{ 1024u };
    UInt32 m_dedupMaskWordCount{ 0u };   ///< Dedup bitmask words per ring slot (one bit per virtual page).
    UInt32 m_maxConcurrentFetches{ 32u };
    PageFetchFn m_fetchCallback{ nullptr };
    PageFetchBatchFn m_fetchBatchCallback{ nullptr };
    void* m_fetchUserData{ nullptr };

    FeedbackSlot m_feedbackRing[kFeedbackSlotCount]{};
    gp::Vector<UInt8> m_feedbackScratch{};   ///< CPU copy of the slot being parsed, reused across frames.
    UInt64 m_frameIndex{ 0u };

    gp::Map<UInt32, PageKey> m_virtualPageKeys{};
    gp::Map<UInt32, bool> m_inFlightFetches{};
    gp::Map<UInt32, FetchRetryState> m_fetchRetries{};
    gp::Map<UploadTicket, InFlightPageUpload> m_inFlightUploads{};
    PageDependencyTracker m_dependencies;
    gp::Vector<DecodedPageItem> m_waitingPages{};   ///< Decoded pages waiting for their parents (render thread).

    gp::thread::Mutex m_decodedMutex{};
    gp::Vector<DecodedPageItem> m_decodedQueue{};   ///< Worker results, guarded by `m_decodedMutex`.

    UInt64 m_totalFetchFailures{ 0u };
    UInt64 m_totalFeedbackRequests{ 0u };
    UInt64 m_totalPagesStreamed{ 0u };
};

}   // namespace gp::renderer
