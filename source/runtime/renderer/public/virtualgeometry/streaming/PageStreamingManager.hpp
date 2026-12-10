// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPage.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // `BufferRef` needs the complete type.
#include "resources/GpuUploader.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include <cstddef>   // IWYU pragma: keep
#include <mutex>
#include <type_traits>

namespace gp::renderer
{

/// @brief One missing-page request emitted by GPU DAG traversal into the GPU feedback ring buffer (8 bytes).
struct PageFeedbackEntry
{
public:
    UInt32 virtualPageId{ kInvalidVirtualPageId };   ///< Requested non-resident virtual page ID.
    UInt32 priority{ 0u };                           ///< Higher = more urgent (e.g. quantized screen-space error).
};

/// @brief Header at byte offset 0 of each GPU feedback ring buffer slot (16 bytes).
struct PageFeedbackHeader
{
public:
    UInt32 requestCount{ 0u };   ///< Atomic counter incremented by GPU traversal (`<= capacity` stored).
    UInt32 capacity{ 0u };       ///< Maximum `PageFeedbackEntry` records that fit in this ring slot.
    UInt32 droppedCount{ 0u };   ///< Number of requests dropped because `requestCount >= capacity`.
    UInt32 reserved{ 0u };       ///< Reserved padding (0).
};

/// @brief Callback invoked by `PageStreamingManager::update()` to schedule an async ranged read + decode (e.g.
///        `AssetIOThread` + `JobSystem` zstd decode) off the render thread.
/// @param[in] virtualPageId Target virtual page ID to stream.
/// @param[in] key Logical `(meshId, localPageIndex)` of the missing page.
/// @param[in] priority Request priority from GPU feedback.
/// @param[in] userData Opaque host context pointer.
using PageFetchFn = void (*)(UInt32 virtualPageId, PageKey key, UInt32 priority, void* userData);

/// @brief Configuration for `PageStreamingManager`.
struct PageStreamingManagerDesc
{
public:
    GeometryPagePool* pagePool{ nullptr };   ///< Target fixed-slot GPU page pool + residency table (non-null).
    GpuUploader* uploader{ nullptr };        ///< Budgeted async GPU uploader (non-null).
    UInt32 maxRequestsPerFrame{ 1024u };     ///< Capacity of each GPU feedback ring slot in `PageFeedbackEntry` items.
    UInt32 maxConcurrentFetches{ 32u };      ///< Maximum simultaneous in-flight async page fetches.
    PageFetchFn fetchCallback{ nullptr };    ///< Host async ranged-read + decode callback.
    void* fetchUserData{ nullptr };          ///< Opaque pointer passed to `fetchCallback`.
};

/// @brief Runtime telemetry snapshot for `PageStreamingManager`.
struct PageStreamingStats
{
public:
    UInt64 frameIndex{ 0u };                   ///< Current streaming frame counter.
    UInt32 pendingFetchCount{ 0u };            ///< Pages currently awaiting async I/O + decode completion.
    UInt32 pendingUploadCount{ 0u };           ///< Pages currently awaiting `GpuUploader` transfer retirement.
    UInt64 totalFeedbackRequests{ 0u };        ///< Cumulative feedback entries read back across all frames.
    UInt64 totalPagesStreamed{ 0u };           ///< Cumulative streaming pages promoted to `Resident`.
    UInt64 totalFallbackSubstitutions{ 0u };   ///< Cumulative non-resident clusters substituted by a resident ancestor.
};

/// @brief Asynchronous virtual geometry page streaming feedback loop (`RND-1203`).
/// @details Coordinates the complete zero-hitch streaming cycle:
///          1. **GPU Feedback Ring (`rdg::kMaxFramesInFlight` slots):** GPU DAG traversal writes missing
///             `virtualPageId`s into the active ring slot; the render thread reads back the slot from
///             `kMaxFramesInFlight` frames ago without stalling the GPU.
///          2. **Async Fetch & Decode:** Deduplicates missing pages, orders by priority, and invokes `fetchCallback`
///             (wired to `AssetIOThread` ranged reads + `JobSystem` zstd decode in `engine`).
///          3. **Budgeted Transfer Upload:** Worker threads push decoded page bytes via `submitDecodedPage(...)`. On
///             the render thread, `update()` allocates a slot in `GeometryPagePool` (triggering O(1) LRU eviction under
///             VRAM pressure), marks it `PendingUpload`, and enqueues it into `GpuUploader` (transfer queue).
///          4. **Residency Patching:** When `GpuUploader::advanceFrame()` retires the transfer, the completion callback
///             marks the page `Resident` and `syncResidencyTableToGpu()` patches the GPU residency table.
///          5. **Graceful Parent Fallback:** While a child page is streaming, `evaluateResidentLodCut` substitutes the
///             nearest resident ancestor cluster (guaranteed to terminate at always-resident Root Page 0).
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
    /// @return True on success.
    [[nodiscard]] bool registerMesh(UInt32 meshId, UInt32 pageCount, VirtualPageRange& outRange) noexcept;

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
    [[nodiscard]] bool submitFeedbackEntries(gp::ConstVectorView<PageFeedbackEntry> entries) noexcept;

    /// @brief Thread-safe completion hook called by async I/O + decode workers once a page's raw bytes are ready.
    /// @param[in] virtualPageId Target virtual page ID.
    /// @param[in] decodedBytes Decoded self-contained `ClusterPage` binary payload.
    void submitDecodedPage(UInt32 virtualPageId, gp::Vector<UInt8> decodedBytes) noexcept;

    /// @brief Marks the active feedback ring slot as having GPU-written feedback entries pending deferred readback.
    void markFeedbackSlotActive() noexcept;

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

    /// @brief Evaluates the view-dependent LOD cut with graceful fallback to the nearest resident ancestor whenever a
    ///        desired child page is not yet resident in `GeometryPagePool`.
    /// @details Resident clusters touch their owning page in `GeometryPagePool` (keeping active pages MRU). Missing
    ///          child pages are appended to `outMissingPages` (for feedback submission) while their nearest resident
    ///          ancestor cluster (guaranteed to terminate at pinned Root Page 0) is emitted into `outResidentClusters`.
    /// @param[in] groups DAG `ClusterGroup` array.
    /// @param[in] clusterSourceGroups Parallel `clusterSourceGroups[c]` array (`kClusterDagLeafSourceGroup` for
    /// leaves).
    /// @param[in] fixups Per-cluster `ClusterPageFixupEntry` table from `RC-1201`.
    /// @param[in] baseVirtualPageId Mesh's base virtual page ID (`range.baseVirtualPageId`).
    /// @param[in] cameraPosition Camera position in mesh-local space.
    /// @param[in] projScale Perspective pixel projection scale (`0.5 * H * P[1][1]`).
    /// @param[in] pixelErrorThreshold Maximum tolerated screen-space error in pixels (e.g. `1.0f`).
    /// @param[out] outResidentClusters Receives resident cluster indices guaranteed to render with zero missing
    /// geometry.
    /// @param[out] outMissingPages Receives feedback entries for non-resident child pages needed to refine the cut.
    void evaluateResidentLodCut(
        gp::ConstVectorView<rendercore::ClusterGroup> groups,
        gp::ConstVectorView<UInt32> clusterSourceGroups,
        gp::ConstVectorView<rendercore::ClusterPageFixupEntry> fixups,
        UInt32 baseVirtualPageId,
        const math::Vector3<Float32>& cameraPosition,
        Float32 projScale,
        Float32 pixelErrorThreshold,
        gp::Vector<UInt32>& outResidentClusters,
        gp::Vector<PageFeedbackEntry>& outMissingPages
    ) noexcept;

    /// @brief Returns current streaming telemetry counters.
    [[nodiscard]] PageStreamingStats getStats() const noexcept;

private:
    /// @brief One GPU feedback ring buffer slot.
    struct FeedbackSlot
    {
        rhi::resource::BufferRef buffer{};
        gp::Vector<PageFeedbackEntry> cpuMirror{};
        bool hasPendingData{ false };
        bool hasCpuMirror{ false };
    };

    /// @brief One decoded page waiting in the thread-safe queue for render-thread GPU upload.
    struct DecodedPageItem
    {
        UInt32 virtualPageId{ kInvalidVirtualPageId };
        gp::Vector<UInt8> bytes{};
    };

    /// @brief Tracking record for an in-flight `GpuUploader` transfer.
    struct InFlightPageUpload
    {
        UInt32 virtualPageId{ kInvalidVirtualPageId };
        UInt32 byteSize{ 0u };
    };

    /// @brief Static trampoline invoked by `GpuUploader::advanceFrame()` when a page transfer retires.
    static void onUploadTicketComplete(UploadTicket ticket, void* userData) noexcept;

    /// @brief Reads back `slotIdx` from the GPU feedback ring, resets its header, and dispatches missing-page fetches.
    void processFeedbackSlot(UInt32 slotIdx) noexcept;

    /// @brief Resets a feedback ring slot's `PageFeedbackHeader` to `{ 0, capacity, 0, 0 }`.
    void resetFeedbackSlot(UInt32 slotIdx) noexcept;

    GeometryPagePool* m_pagePool{ nullptr };
    GpuUploader* m_uploader{ nullptr };
    UInt32 m_maxRequestsPerFrame{ 1024u };
    UInt32 m_maxConcurrentFetches{ 32u };
    PageFetchFn m_fetchCallback{ nullptr };
    void* m_fetchUserData{ nullptr };

    FeedbackSlot m_feedbackRing[rdg::kMaxFramesInFlight]{};
    UInt64 m_frameIndex{ 0u };

    gp::Map<UInt32, PageKey> m_virtualPageKeys{};
    gp::Map<UInt32, bool> m_inFlightFetches{};
    gp::Map<UploadTicket, InFlightPageUpload> m_inFlightUploads{};

    std::mutex m_decodedMutex{};
    gp::Vector<DecodedPageItem> m_decodedQueue{};

    UInt64 m_totalFeedbackRequests{ 0u };
    UInt64 m_totalPagesStreamed{ 0u };
    UInt64 m_totalFallbackSubstitutions{ 0u };
};

static_assert(sizeof(PageFeedbackEntry) == 8u);
static_assert(std::is_trivially_copyable_v<PageFeedbackEntry>);
static_assert(sizeof(PageFeedbackHeader) == 16u);
static_assert(std::is_trivially_copyable_v<PageFeedbackHeader>);

}   // namespace gp::renderer
