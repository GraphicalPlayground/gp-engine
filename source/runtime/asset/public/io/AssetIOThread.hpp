// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "io/AssetIORequest.hpp"
#include "platforms/base/system/Thread.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/jobs/JobSystemForward.hpp"
#include "threading/sync/JobCounter.hpp"
#include "threading/sync/Mutex.hpp"

namespace gp::asset
{

/// @brief Configuration for `AssetIOThread::initialize`.
struct AssetIOThreadDesc
{
public:
    /// @brief Optional `JobSystem` used to execute zstd decompression, payload validation, and completion callbacks.
    /// @details When null (or uninitialized), completions run directly on the I/O thread as a fallback.
    gp::thread::JobSystem* jobSystem{ nullptr };

    /// @brief Optional positional file reader override (for tests or custom storage).
    /// @details When null, `AssetIOThread` uses `VirtualFileSystem::readBytesAt` (ADR-0060 positional reads).
    ///          Caller retains ownership and must keep the reader alive until `shutdown()` returns.
    IAssetFileReader* fileReader{ nullptr };

    /// @brief Debug name assigned to the dedicated OS I/O thread.
    const char* threadName{ "GP_AssetIO" };
};

/// @brief Dedicated OS thread servicing priority-ordered ranged asset reads with `JobSystem` decode completions.
/// @details Keeps blocking storage I/O off `JobSystem` worker fibers. Pending requests are ordered by descending
///          `StreamPriority` with FIFO ordering within the same priority tier. When idle, the thread parks in the
///          OS kernel via `gp::platform::Futex` with zero busy-spinning. Completed reads dispatch a `JobSystem` job
///          that performs zstd decompression, optional payload validation, and completion delivery.
class GP_ASSET_API AssetIOThread final
{
private:
    /// @brief Internal queued request entry stored in the priority binary max-heap.
    struct PendingEntry
    {
        AssetIORequestHandle handle{ kInvalidAssetIORequestHandle };
        UInt64 sequence{ 0u };
        AssetIORequest request{};
    };

    /// @brief Heap-allocated payload transferred from the I/O thread to a `JobSystem` completion worker.
    struct CompletionTask;

public:
    /// @brief Constructs an uninitialized `AssetIOThread`.
    [[nodiscard]] AssetIOThread() noexcept = default;

    /// @brief Destructor. Calls `shutdown()` if still running.
    ~AssetIOThread() noexcept;

    AssetIOThread(const AssetIOThread&) = delete;
    AssetIOThread& operator=(const AssetIOThread&) = delete;
    AssetIOThread(AssetIOThread&&) = delete;
    AssetIOThread& operator=(AssetIOThread&&) = delete;

public:
    /// @brief Spawns the dedicated OS I/O thread and prepares the request priority queue.
    /// @param[in] desc Optional configuration (job system, custom file reader, thread name).
    /// @return True if the thread started successfully, false if already running or OS thread creation failed.
    [[nodiscard]] bool initialize(const AssetIOThreadDesc& desc = AssetIOThreadDesc{}) noexcept;

    /// @brief Stops the I/O thread, cancels remaining queued requests, joins the thread, and drains in-flight
    ///        completion jobs.
    /// @note Safe to call multiple times; no-op when not running.
    void shutdown() noexcept;

    /// @brief Checks whether the dedicated I/O thread is currently initialized and active.
    /// @return True if running, false otherwise.
    [[nodiscard]] bool isRunning() const noexcept;

    /// @brief Enqueues a ranged asset read request and wakes the I/O thread.
    /// @param[in] request Request parameters and completion callback.
    /// @return Monotonic `AssetIORequestHandle` on success, or `kInvalidAssetIORequestHandle` if not running or
    ///         the request URI is empty.
    [[nodiscard]] AssetIORequestHandle submit(AssetIORequest request) noexcept;

    /// @brief Cancels a previously submitted request if it has not yet completed.
    /// @details If the request is still queued, it is removed before any file read occurs and its completion callback
    ///          receives `AssetIOStatus::Cancelled`. If the request is currently mid-read, decompression and validation
    ///          are skipped and the completion callback receives `AssetIOStatus::Cancelled`.
    /// @param[in] handle Request handle returned by `submit()`.
    /// @return True if a matching queued or active request was cancelled, false if unknown or already finished.
    bool cancel(AssetIORequestHandle handle) noexcept;

private:
    /// @brief OS thread entry point trampoline.
    /// @param[in] userData Pointer to the owning `AssetIOThread`.
    /// @return Thread exit code (`0u`).
    static UInt32 threadEntry(void* userData) noexcept;

    /// @brief `JobSystem` entry point executing decompression, validation, and completion delivery.
    /// @param[in] userData Pointer to a heap-allocated `CompletionTask`.
    static void completionJobEntry(void* userData) noexcept;

    /// @brief Main loop executed on the dedicated OS I/O thread.
    void runLoop() noexcept;

    /// @brief Executes decompression, validation, and completion callback for one read task, then deletes `task`.
    /// @param[in] task Heap-allocated completion task to process and free.
    static void executeCompletion(CompletionTask* task) noexcept;

    /// @brief Delivers a cancelled result for `entry` without performing any storage I/O.
    /// @param[in] entry Cancelled request entry.
    static void deliverCancelled(PendingEntry& entry) noexcept;

    /// @brief Compares two pending entries so higher priority (and earlier sequence on ties) sorts first.
    /// @param[in] lhs First entry.
    /// @param[in] rhs Second entry.
    /// @return True if `lhs` has strictly higher scheduling precedence than `rhs`.
    [[nodiscard]] static bool hasHigherPrecedence(const PendingEntry& lhs, const PendingEntry& rhs) noexcept;

    /// @brief Inserts `entry` into the binary max-heap `m_pendingHeap` (caller must hold `m_queueMutex`).
    /// @param[in] entry Request entry to push.
    void pushHeapLocked(PendingEntry&& entry) noexcept;

    /// @brief Removes and returns the highest-precedence entry from `m_pendingHeap` (caller must hold `m_queueMutex`).
    /// @return Highest-precedence pending entry.
    [[nodiscard]] PendingEntry popHeapLocked() noexcept;

    /// @brief Restores max-heap order starting at `index` moving downward (caller must hold `m_queueMutex`).
    /// @param[in] index Root index to sift down.
    void siftDownLocked(USize index) noexcept;

    /// @brief Restores max-heap order starting at `index` moving upward (caller must hold `m_queueMutex`).
    /// @param[in] index Leaf index to sift up.
    void siftUpLocked(USize index) noexcept;

private:
    gp::thread::JobSystem* m_jobSystem{ nullptr };
    IAssetFileReader* m_fileReader{ nullptr };
    gp::platform::Thread m_thread{};
    gp::thread::Mutex m_queueMutex{};
    gp::Vector<PendingEntry> m_pendingHeap{};
    gp::Vector<PendingEntry> m_cancelledPending{};
    gp::thread::Atomic<UInt32> m_wakeEpoch{ 0u };
    gp::thread::Atomic<UInt8> m_isRunning{ 0u };
    gp::thread::Atomic<UInt8> m_activeCancelled{ 0u };
    gp::thread::JobCounter m_completionCounter{};
    AssetIORequestHandle m_activeHandle{ kInvalidAssetIORequestHandle };
    AssetIORequestHandle m_nextHandle{ 1ull };
    UInt64 m_nextSequence{ 1ull };
    bool m_stopRequested{ false };
};

}   // namespace gp::asset
