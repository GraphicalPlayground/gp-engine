// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "io/AssetIOThread.hpp"
#include "platforms/base/system/Futex.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/sync/UniqueLock.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include <utility>
#include <zstd.h>

namespace gp::asset
{

namespace
{

/// @brief Default `IAssetFileReader` backed by `VirtualFileSystem::readBytesAt` (ADR-0060 positional reads).
class VfsAssetFileReader final : public IAssetFileReader
{
public:
    /// @copydoc IAssetFileReader::readAt
    [[nodiscard]] AssetFileReadStatus readAt(
        const gp::StringView uri,
        const UInt64 offset,
        void* const outBuffer,
        const USize bytesToRead,
        USize& outBytesRead
    ) noexcept override
    {
        outBytesRead = 0u;
        const gp::Expected<USize, gp::vfs::VfsError> result =
            gp::vfs::VirtualFileSystem::readBytesAt(uri, offset, outBuffer, bytesToRead);
        if (!result.hasValue())
        {
            return AssetFileReadStatus::IoError;
        }

        outBytesRead = result.value();
        return AssetFileReadStatus::Ok;
    }
};

/// @brief Returns the process-wide default VFS positional reader instance.
/// @return Reference to the stateless VFS reader.
[[nodiscard]] IAssetFileReader& getDefaultVfsFileReader() noexcept
{
    static VfsAssetFileReader s_reader{};
    return s_reader;
}

/// @brief Maps `StreamPriority` to the corresponding `gp::thread::JobPriority` band.
/// @param[in] priority Asset streaming priority.
/// @return Matching job priority.
[[nodiscard]] gp::thread::JobPriority mapStreamToJobPriority(const StreamPriority priority) noexcept
{
    switch (priority)
    {
    case StreamPriority::Critical:
    case StreamPriority::High:
        return gp::thread::JobPriority::High;
    case StreamPriority::Normal:
        return gp::thread::JobPriority::Normal;
    case StreamPriority::Low:
    default:
        return gp::thread::JobPriority::Low;
    }
}

}   // namespace

struct AssetIOThread::CompletionTask
{
    AssetIORequestHandle handle{ kInvalidAssetIORequestHandle };
    AssetId assetId{ kInvalidAssetId };
    ChunkType chunkType{ ChunkType::Unknown };
    ChunkCompression compression{ ChunkCompression::None };
    UInt64 storedSize{ 0u };
    UInt64 rawSize{ 0u };
    AssetIOStatus status{ AssetIOStatus::Ok };
    gp::Vector<UInt8> storedBytes{};
    AssetIOValidateFn validateFn{ nullptr };
    void* validateUserData{ nullptr };
    AssetIOCompletionFn onComplete{ nullptr };
    void* userData{ nullptr };
};

AssetIOThread::~AssetIOThread() noexcept
{
    shutdown();
}

bool AssetIOThread::initialize(const AssetIOThreadDesc& desc) noexcept
{
    if (m_isRunning.load(gp::MemoryOrder::Acquire) != 0u)
    {
        return false;
    }

    m_jobSystem = desc.jobSystem;
    m_fileReader = (desc.fileReader != nullptr) ? desc.fileReader : &getDefaultVfsFileReader();
    m_stopRequested = false;
    m_activeHandle = kInvalidAssetIORequestHandle;
    m_activeCancelled.store(0u, gp::MemoryOrder::Release);
    m_pendingHeap.clear();
    m_cancelledPending.clear();

    gp::platform::ThreadDesc threadDesc{};
    threadDesc.name = (desc.threadName != nullptr) ? desc.threadName : "GP_AssetIO";
    threadDesc.entry = &AssetIOThread::threadEntry;
    threadDesc.userData = this;

    m_isRunning.store(1u, gp::MemoryOrder::Release);
    const gp::platform::ThreadResult startResult = m_thread.start(threadDesc);
    if (startResult != gp::platform::ThreadResult::Success)
    {
        m_isRunning.store(0u, gp::MemoryOrder::Release);
        m_jobSystem = nullptr;
        m_fileReader = nullptr;
        return false;
    }

    return true;
}

void AssetIOThread::shutdown() noexcept
{
    if (m_isRunning.load(gp::MemoryOrder::Acquire) == 0u && !m_thread.isJoinable())
    {
        return;
    }

    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_queueMutex);
        m_stopRequested = true;
        if (m_activeHandle != kInvalidAssetIORequestHandle)
        {
            m_activeCancelled.store(1u, gp::MemoryOrder::Release);
        }
    }

    m_isRunning.store(0u, gp::MemoryOrder::Release);
    m_wakeEpoch.fetchAdd(1u, gp::MemoryOrder::AcqRel);
    gp::platform::Futex::wakeAll(m_wakeEpoch);

    if (m_thread.isJoinable())
    {
        [[maybe_unused]] const gp::platform::ThreadResult joinResult = m_thread.join();
    }

    if (m_jobSystem != nullptr && m_jobSystem->isInitialized())
    {
        [[maybe_unused]] const gp::thread::JobSystemResult waitResult =
            m_jobSystem->waitForCounter(m_completionCounter, 0u);
    }

    m_jobSystem = nullptr;
    m_fileReader = nullptr;
}

bool AssetIOThread::isRunning() const noexcept
{
    return m_isRunning.load(gp::MemoryOrder::Acquire) != 0u;
}

AssetIORequestHandle AssetIOThread::submit(AssetIORequest request) noexcept
{
    if (m_isRunning.load(gp::MemoryOrder::Acquire) == 0u || request.uri.isEmpty())
    {
        return kInvalidAssetIORequestHandle;
    }

    AssetIORequestHandle assignedHandle = kInvalidAssetIORequestHandle;
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_queueMutex);
        if (m_stopRequested)
        {
            return kInvalidAssetIORequestHandle;
        }

        assignedHandle = m_nextHandle++;
        PendingEntry entry{};
        entry.handle = assignedHandle;
        entry.sequence = m_nextSequence++;
        entry.request = std::move(request);
        pushHeapLocked(std::move(entry));
    }

    m_wakeEpoch.fetchAdd(1u, gp::MemoryOrder::AcqRel);
    gp::platform::Futex::wakeOne(m_wakeEpoch);
    return assignedHandle;
}

bool AssetIOThread::cancel(const AssetIORequestHandle handle) noexcept
{
    if (handle == kInvalidAssetIORequestHandle)
    {
        return false;
    }

    bool cancelled = false;
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_queueMutex);

        if (m_activeHandle == handle)
        {
            m_activeCancelled.store(1u, gp::MemoryOrder::Release);
            cancelled = true;
        }
        else
        {
            for (USize i = 0u; i < m_pendingHeap.size(); ++i)
            {
                if (m_pendingHeap[i].handle == handle)
                {
                    m_cancelledPending.pushBack(std::move(m_pendingHeap[i]));
                    const USize lastIndex = m_pendingHeap.size() - 1u;
                    if (i != lastIndex)
                    {
                        m_pendingHeap[i] = std::move(m_pendingHeap[lastIndex]);
                        m_pendingHeap.popBack();
                        siftUpLocked(i);
                        siftDownLocked(i);
                    }
                    else
                    {
                        m_pendingHeap.popBack();
                    }
                    cancelled = true;
                    break;
                }
            }
        }
    }

    if (cancelled)
    {
        m_wakeEpoch.fetchAdd(1u, gp::MemoryOrder::AcqRel);
        gp::platform::Futex::wakeOne(m_wakeEpoch);
    }

    return cancelled;
}

UInt32 AssetIOThread::threadEntry(void* const userData) noexcept
{
    AssetIOThread* const self = static_cast<AssetIOThread*>(userData);
    if (self != nullptr)
    {
        self->runLoop();
    }
    return 0u;
}

void AssetIOThread::completionJobEntry(void* const userData) noexcept
{
    CompletionTask* const task = static_cast<CompletionTask*>(userData);
    executeCompletion(task);
}

void AssetIOThread::runLoop() noexcept
{
    for (;;)
    {
        gp::Vector<PendingEntry> cancelledBatch{};
        PendingEntry activeEntry{};
        bool hasActive = false;
        bool shouldExit = false;

        {
            gp::thread::UniqueLock<gp::thread::Mutex> lock(m_queueMutex);

            if (!m_cancelledPending.isEmpty())
            {
                cancelledBatch = std::move(m_cancelledPending);
                m_cancelledPending.clear();
            }

            if (m_stopRequested)
            {
                while (!m_pendingHeap.isEmpty())
                {
                    cancelledBatch.pushBack(popHeapLocked());
                }
                shouldExit = true;
            }
            else if (!m_pendingHeap.isEmpty())
            {
                activeEntry = popHeapLocked();
                m_activeHandle = activeEntry.handle;
                m_activeCancelled.store(0u, gp::MemoryOrder::Release);
                hasActive = true;
            }
            else if (cancelledBatch.isEmpty())
            {
                const UInt32 epoch = m_wakeEpoch.load(gp::MemoryOrder::Acquire);
                lock.unlock();
                [[maybe_unused]] const gp::platform::FutexResult waitResult =
                    gp::platform::Futex::waitOnAddress(m_wakeEpoch, epoch);
                continue;
            }
        }

        for (USize i = 0u; i < cancelledBatch.size(); ++i)
        {
            deliverCancelled(cancelledBatch[i]);
        }

        if (shouldExit)
        {
            return;
        }

        if (!hasActive)
        {
            continue;
        }

        gp::Vector<UInt8> storedBytes{};
        AssetIOStatus ioStatus = AssetIOStatus::Ok;

        if (m_activeCancelled.load(gp::MemoryOrder::Acquire) != 0u)
        {
            ioStatus = AssetIOStatus::Cancelled;
        }
        else if (activeEntry.request.storedSize > 0u)
        {
            const USize bytesToRead = static_cast<USize>(activeEntry.request.storedSize);
            storedBytes.resizeUninitialized(bytesToRead);

            USize bytesRead = 0u;
            const AssetFileReadStatus readStatus = m_fileReader->readAt(
                activeEntry.request.uri.view(), activeEntry.request.offset, storedBytes.data(), bytesToRead, bytesRead
            );

            if (readStatus != AssetFileReadStatus::Ok)
            {
                ioStatus = AssetIOStatus::IoError;
                storedBytes.clear();
            }
            else if (bytesRead != bytesToRead)
            {
                ioStatus = AssetIOStatus::ShortRead;
                storedBytes.clear();
            }
        }

        {
            gp::thread::UniqueLock<gp::thread::Mutex> lock(m_queueMutex);
            if (m_activeCancelled.load(gp::MemoryOrder::Acquire) != 0u)
            {
                ioStatus = AssetIOStatus::Cancelled;
                storedBytes.clear();
            }
            m_activeHandle = kInvalidAssetIORequestHandle;
            m_activeCancelled.store(0u, gp::MemoryOrder::Release);
        }

        CompletionTask* const task = new CompletionTask{};
        task->handle = activeEntry.handle;
        task->assetId = activeEntry.request.assetId;
        task->chunkType = activeEntry.request.chunkType;
        task->compression = activeEntry.request.compression;
        task->storedSize = activeEntry.request.storedSize;
        task->rawSize = activeEntry.request.rawSize;
        task->status = ioStatus;
        task->storedBytes = std::move(storedBytes);
        task->validateFn = activeEntry.request.validateFn;
        task->validateUserData = activeEntry.request.validateUserData;
        task->onComplete = activeEntry.request.onComplete;
        task->userData = activeEntry.request.userData;

        if (m_jobSystem != nullptr && m_jobSystem->isInitialized())
        {
            const gp::thread::JobPriority jobPriority = mapStreamToJobPriority(activeEntry.request.priority);
            const gp::thread::JobSystemResult dispatchResult = m_jobSystem->dispatch(
                &AssetIOThread::completionJobEntry,
                task,
                &m_completionCounter,
                jobPriority,
                gp::thread::FiberStackTier::Standard64KiB,
                gp::thread::JobFlags::ForceGlobalQueue
            );

            if (dispatchResult != gp::thread::JobSystemResult::Success)
            {
                executeCompletion(task);
            }
        }
        else
        {
            executeCompletion(task);
        }
    }
}

void AssetIOThread::executeCompletion(CompletionTask* const task) noexcept
{
    if (task == nullptr)
    {
        return;
    }

    AssetIOResult result{};
    result.handle = task->handle;
    result.assetId = task->assetId;
    result.chunkType = task->chunkType;
    result.status = task->status;

    if (result.status == AssetIOStatus::Ok)
    {
        if (task->compression == ChunkCompression::None)
        {
            if (task->storedSize != task->rawSize)
            {
                result.status = AssetIOStatus::ValidationFailed;
            }
            else
            {
                result.data = std::move(task->storedBytes);
            }
        }
        else if (task->compression == ChunkCompression::Zstd)
        {
            if (task->storedBytes.isEmpty())
            {
                result.status = AssetIOStatus::DecompressFailed;
            }
            else
            {
                const USize expectedRawSize = static_cast<USize>(task->rawSize);
                gp::Vector<UInt8> decoded{};
                if (expectedRawSize > 0u)
                {
                    decoded.resizeUninitialized(expectedRawSize);
                }

                const size_t zstdResult = ZSTD_decompress(
                    decoded.data(), expectedRawSize, task->storedBytes.data(), task->storedBytes.size()
                );

                if (ZSTD_isError(zstdResult) != 0u || static_cast<USize>(zstdResult) != expectedRawSize)
                {
                    result.status = AssetIOStatus::DecompressFailed;
                }
                else
                {
                    result.data = std::move(decoded);
                }
            }
        }
        else
        {
            result.status = AssetIOStatus::ValidationFailed;
        }
    }

    if (result.status == AssetIOStatus::Ok && task->validateFn != nullptr)
    {
        const gp::ConstVectorView<UInt8> payloadView(result.data.data(), result.data.size());
        if (!task->validateFn(payloadView, task->validateUserData))
        {
            result.status = AssetIOStatus::ValidationFailed;
            result.data.clear();
        }
    }

    const AssetIOCompletionFn onComplete = task->onComplete;
    void* const userData = task->userData;
    delete task;

    if (onComplete != nullptr)
    {
        onComplete(std::move(result), userData);
    }
}

void AssetIOThread::deliverCancelled(PendingEntry& entry) noexcept
{
    if (entry.request.onComplete == nullptr)
    {
        return;
    }

    AssetIOResult result{};
    result.handle = entry.handle;
    result.assetId = entry.request.assetId;
    result.chunkType = entry.request.chunkType;
    result.status = AssetIOStatus::Cancelled;
    entry.request.onComplete(std::move(result), entry.request.userData);
}

bool AssetIOThread::hasHigherPrecedence(const PendingEntry& lhs, const PendingEntry& rhs) noexcept
{
    const UInt8 lhsPriority = static_cast<UInt8>(lhs.request.priority);
    const UInt8 rhsPriority = static_cast<UInt8>(rhs.request.priority);
    if (lhsPriority != rhsPriority)
    {
        return lhsPriority > rhsPriority;
    }
    return lhs.sequence < rhs.sequence;
}

void AssetIOThread::pushHeapLocked(PendingEntry&& entry) noexcept
{
    m_pendingHeap.pushBack(std::move(entry));
    siftUpLocked(m_pendingHeap.size() - 1u);
}

AssetIOThread::PendingEntry AssetIOThread::popHeapLocked() noexcept
{
    PendingEntry top = std::move(m_pendingHeap[0u]);
    const USize lastIndex = m_pendingHeap.size() - 1u;
    if (lastIndex > 0u)
    {
        m_pendingHeap[0u] = std::move(m_pendingHeap[lastIndex]);
        m_pendingHeap.popBack();
        siftDownLocked(0u);
    }
    else
    {
        m_pendingHeap.popBack();
    }
    return top;
}

void AssetIOThread::siftUpLocked(USize index) noexcept
{
    while (index > 0u)
    {
        const USize parent = (index - 1u) / 2u;
        if (!hasHigherPrecedence(m_pendingHeap[index], m_pendingHeap[parent]))
        {
            break;
        }
        std::swap(m_pendingHeap[index], m_pendingHeap[parent]);
        index = parent;
    }
}

void AssetIOThread::siftDownLocked(USize index) noexcept
{
    const USize count = m_pendingHeap.size();
    for (;;)
    {
        const USize left = (2u * index) + 1u;
        const USize right = left + 1u;
        USize best = index;

        if (left < count && hasHigherPrecedence(m_pendingHeap[left], m_pendingHeap[best]))
        {
            best = left;
        }
        if (right < count && hasHigherPrecedence(m_pendingHeap[right], m_pendingHeap[best]))
        {
            best = right;
        }
        if (best == index)
        {
            break;
        }

        std::swap(m_pendingHeap[index], m_pendingHeap[best]);
        index = best;
    }
}

}   // namespace gp::asset
