// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "streaming/AssetStreamer.hpp"
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "format/AssetBlobHeader.hpp"
#include "format/AssetBlobValidation.hpp"
#include "io/AssetIOThread.hpp"
#include "manifest/AssetManifest.hpp"
#include "memory/Memory.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <utility>

namespace gp::asset
{

struct AssetStreamer::AssetRecord
{
    AssetId id{ kInvalidAssetId };
    AssetType type{ AssetType::Unknown };
    gp::String uri{};
    AssetState state{ AssetState::Unloaded };
    IoStage ioStage{ IoStage::None };
    StreamPriority priority{ StreamPriority::Normal };
    UInt32 refCount{ 0u };
    UInt64 residentBytes{ 0u };
    UInt64 lastUsedTick{ 0u };
    UInt64 expectedTotalSize{ 0u };
    AssetIORequestHandle activeIoHandle{ kInvalidAssetIORequestHandle };
    gp::Vector<UInt8> blobBytes{};
    gp::Vector<AssetId> dependencies{};
    gp::Vector<AssetId> dependents{};
};

AssetStreamer::~AssetStreamer() noexcept
{
    shutdown();
}

bool AssetStreamer::initialize(const AssetStreamerDesc& desc) noexcept
{
    if (m_isInitialized || desc.ioThread == nullptr || desc.manifest == nullptr)
    {
        return false;
    }

    m_ioThread = desc.ioThread;
    m_manifest = desc.manifest;
    m_memoryBudgetBytes = desc.memoryBudgetBytes;
    m_residentBytes = 0u;
    m_accessClock = 1u;
    m_isInitialized = true;
    return true;
}

void AssetStreamer::shutdown() noexcept
{
    if (!m_isInitialized)
    {
        return;
    }

    for (USize i = 0u; i < m_recordList.size(); ++i)
    {
        AssetRecord* const record = m_recordList[i];
        if (record->activeIoHandle != kInvalidAssetIORequestHandle)
        {
            [[maybe_unused]] const bool cancelled = m_ioThread->cancel(record->activeIoHandle);
            record->activeIoHandle = kInvalidAssetIORequestHandle;
        }
        if (record->state == AssetState::Loaded)
        {
            const AssetTypeHandler* const handler = findHandler(record->type);
            if (handler != nullptr && handler->onUnload != nullptr)
            {
                handler->onUnload(record->id, handler->userData);
            }
        }
        delete record;
    }

    m_recordList.clear();
    m_recordIndexById.clear();
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_completionMutex);
        m_completedQueue.clear();
    }

    m_residentBytes = 0u;
    m_ioThread = nullptr;
    m_manifest = nullptr;
    m_isInitialized = false;
}

bool AssetStreamer::isInitialized() const noexcept
{
    return m_isInitialized;
}

bool AssetStreamer::registerHandler(const AssetTypeHandler& handler) noexcept
{
    if (handler.type == AssetType::Unknown)
    {
        return false;
    }

    for (USize i = 0u; i < m_handlers.size(); ++i)
    {
        if (m_handlers[i].type == handler.type)
        {
            m_handlers[i] = handler;
            return true;
        }
    }

    m_handlers.pushBack(handler);
    return true;
}

AssetState AssetStreamer::request(const AssetId id, const StreamPriority priority) noexcept
{
    if (!m_isInitialized || id == kInvalidAssetId)
    {
        return AssetState::Failed;
    }

    AssetRecord* existing = findRecord(id);
    if (existing != nullptr)
    {
        ++existing->refCount;
        existing->lastUsedTick = ++m_accessClock;
        if (existing->state == AssetState::Loading &&
            static_cast<UInt8>(priority) > static_cast<UInt8>(existing->priority))
        {
            existing->priority = priority;
        }
        return existing->state;
    }

    AssetRecord* const record = new AssetRecord{};
    record->id = id;
    record->refCount = 1u;
    record->priority = priority;
    record->lastUsedTick = ++m_accessClock;

    const USize recordIndex = m_recordList.size();
    m_recordList.pushBack(record);
    m_recordIndexById.insert(id, recordIndex);

    const AssetManifestEntry* const entry = m_manifest->find(id);
    if (entry == nullptr)
    {
        record->state = AssetState::Failed;
        return AssetState::Failed;
    }

    record->type = entry->type;
    record->uri = gp::String(m_manifest->getPath(*entry));
    record->state = AssetState::Loading;

    submitHeaderRead(*record);
    return record->state;
}

void AssetStreamer::release(const AssetId id) noexcept
{
    if (!m_isInitialized || id == kInvalidAssetId)
    {
        return;
    }

    AssetRecord* const record = findRecord(id);
    if (record == nullptr || record->refCount == 0u)
    {
        return;
    }

    --record->refCount;
    record->lastUsedTick = ++m_accessClock;

    if (record->refCount > 0u)
    {
        return;
    }

    if (record->state == AssetState::Loading)
    {
        if (record->activeIoHandle != kInvalidAssetIORequestHandle)
        {
            [[maybe_unused]] const bool cancelled = m_ioThread->cancel(record->activeIoHandle);
            record->activeIoHandle = kInvalidAssetIORequestHandle;
        }
        detachAndReleaseDependencies(*record);
        destroyRecord(id);
        return;
    }

    if (record->state == AssetState::Failed)
    {
        detachAndReleaseDependencies(*record);
        destroyRecord(id);
        return;
    }

    if (record->state == AssetState::Loaded)
    {
        if (m_memoryBudgetBytes == 0u)
        {
            unloadLoadedRecord(*record);
            destroyRecord(id);
        }
        else
        {
            evictToBudget();
        }
    }
}

UInt32 AssetStreamer::pump() noexcept
{
    if (!m_isInitialized)
    {
        return 0u;
    }

    gp::Vector<QueuedCompletion> batch{};
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_completionMutex);
        if (!m_completedQueue.isEmpty())
        {
            batch = std::move(m_completedQueue);
            m_completedQueue.clear();
        }
    }

    for (USize i = 0u; i < batch.size(); ++i)
    {
        processCompletion(std::move(batch[i].ioResult));
    }

    evictToBudget();
    return static_cast<UInt32>(batch.size());
}

AssetState AssetStreamer::getState(const AssetId id) const noexcept
{
    const AssetRecord* const record = findRecord(id);
    return (record != nullptr) ? record->state : AssetState::Unloaded;
}

UInt32 AssetStreamer::getRefCount(const AssetId id) const noexcept
{
    const AssetRecord* const record = findRecord(id);
    return (record != nullptr) ? record->refCount : 0u;
}

UInt64 AssetStreamer::getResidentBytes() const noexcept
{
    return m_residentBytes;
}

UInt64 AssetStreamer::getMemoryBudgetBytes() const noexcept
{
    return m_memoryBudgetBytes;
}

void AssetStreamer::setMemoryBudgetBytes(const UInt64 budgetBytes) noexcept
{
    m_memoryBudgetBytes = budgetBytes;
    if (m_isInitialized)
    {
        evictToBudget();
    }
}

void AssetStreamer::evictUnused() noexcept
{
    if (!m_isInitialized)
    {
        return;
    }

    bool evictedAny = true;
    while (evictedAny)
    {
        evictedAny = false;
        for (USize i = 0u; i < m_recordList.size(); ++i)
        {
            AssetRecord* const record = m_recordList[i];
            if (record->state == AssetState::Loaded && record->refCount == 0u)
            {
                const AssetId victimId = record->id;
                unloadLoadedRecord(*record);
                destroyRecord(victimId);
                evictedAny = true;
                break;
            }
        }
    }
}

AssetStreamerStats AssetStreamer::getStats() const noexcept
{
    AssetStreamerStats stats{};
    stats.residentBytes = m_residentBytes;
    stats.memoryBudgetBytes = m_memoryBudgetBytes;

    for (USize i = 0u; i < m_recordList.size(); ++i)
    {
        switch (m_recordList[i]->state)
        {
        case AssetState::Loading:
            ++stats.loadingCount;
            break;
        case AssetState::Loaded:
            ++stats.loadedCount;
            break;
        case AssetState::Failed:
            ++stats.failedCount;
            break;
        case AssetState::Unloaded:
        default:
            ++stats.unloadedCount;
            break;
        }
    }

    if (m_manifest != nullptr)
    {
        const UInt32 manifestCount = static_cast<UInt32>(m_manifest->getEntries().size());
        const UInt32 trackedActive = stats.loadingCount + stats.loadedCount + stats.failedCount;
        if (manifestCount > trackedActive)
        {
            stats.unloadedCount += (manifestCount - trackedActive);
        }
    }

    return stats;
}

void AssetStreamer::onIoCompleteStatic(AssetIOResult&& result, void* const userData) noexcept
{
    AssetStreamer* const self = static_cast<AssetStreamer*>(userData);
    if (self == nullptr)
    {
        return;
    }

    gp::thread::UniqueLock<gp::thread::Mutex> lock(self->m_completionMutex);
    QueuedCompletion item{};
    item.ioResult = std::move(result);
    self->m_completedQueue.pushBack(std::move(item));
}

AssetStreamer::AssetRecord* AssetStreamer::findRecord(const AssetId id) const noexcept
{
    const USize* const indexPtr = m_recordIndexById.findPtr(id);
    return (indexPtr != nullptr) ? m_recordList[*indexPtr] : nullptr;
}

const AssetTypeHandler* AssetStreamer::findHandler(const AssetType type) const noexcept
{
    for (USize i = 0u; i < m_handlers.size(); ++i)
    {
        if (m_handlers[i].type == type)
        {
            return &m_handlers[i];
        }
    }
    return nullptr;
}

void AssetStreamer::destroyRecord(const AssetId id) noexcept
{
    const USize* const indexPtr = m_recordIndexById.findPtr(id);
    if (indexPtr == nullptr)
    {
        return;
    }

    const USize index = *indexPtr;
    AssetRecord* const doomed = m_recordList[index];
    const USize lastIndex = m_recordList.size() - 1u;

    if (index != lastIndex)
    {
        AssetRecord* const moved = m_recordList[lastIndex];
        m_recordList[index] = moved;
        USize* const movedIndexPtr = m_recordIndexById.findPtr(moved->id);
        if (movedIndexPtr != nullptr)
        {
            *movedIndexPtr = index;
        }
    }

    m_recordList.popBack();
    m_recordIndexById.remove(id);
    delete doomed;
}

void AssetStreamer::submitHeaderRead(AssetRecord& record) noexcept
{
    AssetIORequest req{};
    req.assetId = record.id;
    req.uri = record.uri;
    req.chunkType = ChunkType::Unknown;
    req.compression = ChunkCompression::None;
    req.offset = 0u;
    req.storedSize = sizeof(AssetBlobHeader);
    req.rawSize = sizeof(AssetBlobHeader);
    req.priority = record.priority;
    req.onComplete = &AssetStreamer::onIoCompleteStatic;
    req.userData = this;

    record.ioStage = IoStage::ReadingHeader;
    record.activeIoHandle = m_ioThread->submit(std::move(req));
    if (record.activeIoHandle == kInvalidAssetIORequestHandle)
    {
        markFailedAndPropagate(record);
    }
}

void AssetStreamer::submitBodyRead(AssetRecord& record, const UInt64 bodySize) noexcept
{
    AssetIORequest req{};
    req.assetId = record.id;
    req.uri = record.uri;
    req.chunkType = ChunkType::Unknown;
    req.compression = ChunkCompression::None;
    req.offset = sizeof(AssetBlobHeader);
    req.storedSize = bodySize;
    req.rawSize = bodySize;
    req.priority = record.priority;
    req.onComplete = &AssetStreamer::onIoCompleteStatic;
    req.userData = this;

    record.ioStage = IoStage::ReadingBody;
    record.activeIoHandle = m_ioThread->submit(std::move(req));
    if (record.activeIoHandle == kInvalidAssetIORequestHandle)
    {
        markFailedAndPropagate(record);
    }
}

void AssetStreamer::processCompletion(AssetIOResult&& ioResult) noexcept
{
    AssetRecord* const record = findRecord(ioResult.assetId);
    if (record == nullptr || record->state != AssetState::Loading || record->activeIoHandle != ioResult.handle)
    {
        return;
    }

    record->activeIoHandle = kInvalidAssetIORequestHandle;

    if (ioResult.status != AssetIOStatus::Ok)
    {
        markFailedAndPropagate(*record);
        return;
    }

    if (record->ioStage == IoStage::ReadingHeader)
    {
        handleHeaderRead(*record, std::move(ioResult));
    }
    else if (record->ioStage == IoStage::ReadingBody)
    {
        handleBodyRead(*record, std::move(ioResult));
    }
}

void AssetStreamer::handleHeaderRead(AssetRecord& record, AssetIOResult&& ioResult) noexcept
{
    if (ioResult.data.size() != sizeof(AssetBlobHeader))
    {
        markFailedAndPropagate(record);
        return;
    }

    AssetBlobHeader header{};
    gp::memory::copyMemory(&header, ioResult.data.data(), sizeof(AssetBlobHeader));

    if (header.magic != static_cast<UInt32>(record.type) || header.formatVersion != kAssetBlobFormatVersion ||
        header.headerSize != sizeof(AssetBlobHeader) || header.totalSize < sizeof(AssetBlobHeader))
    {
        markFailedAndPropagate(record);
        return;
    }

    record.expectedTotalSize = header.totalSize;
    record.blobBytes = std::move(ioResult.data);

    if (header.totalSize == sizeof(AssetBlobHeader))
    {
        record.ioStage = IoStage::BlobReady;
        finalizeBlobAndAcquireDeps(record);
        return;
    }

    const UInt64 bodySize = header.totalSize - sizeof(AssetBlobHeader);
    submitBodyRead(record, bodySize);
}

void AssetStreamer::handleBodyRead(AssetRecord& record, AssetIOResult&& ioResult) noexcept
{
    const USize expectedBodySize = static_cast<USize>(record.expectedTotalSize - sizeof(AssetBlobHeader));
    if (ioResult.data.size() != expectedBodySize || record.blobBytes.size() != sizeof(AssetBlobHeader))
    {
        markFailedAndPropagate(record);
        return;
    }

    const USize totalSize = static_cast<USize>(record.expectedTotalSize);
    gp::Vector<UInt8> fullBlob{};
    fullBlob.resizeUninitialized(totalSize);
    gp::memory::copyMemory(fullBlob.data(), record.blobBytes.data(), sizeof(AssetBlobHeader));
    if (expectedBodySize > 0u)
    {
        gp::memory::copyMemory(fullBlob.data() + sizeof(AssetBlobHeader), ioResult.data.data(), expectedBodySize);
    }

    record.blobBytes = std::move(fullBlob);
    record.ioStage = IoStage::BlobReady;
    finalizeBlobAndAcquireDeps(record);
}

void AssetStreamer::finalizeBlobAndAcquireDeps(AssetRecord& record) noexcept
{
    AssetBlobView view{};
    const gp::ConstVectorView<UInt8> blobSpan(record.blobBytes.data(), record.blobBytes.size());
    if (validateAssetBlob(blobSpan, record.type, view) != AssetBlobError::None)
    {
        markFailedAndPropagate(record);
        return;
    }

    const gp::ConstVectorView<AssetId> rawDeps = view.getDependencies();
    gp::Vector<AssetId> uniqueDeps{};
    for (USize i = 0u; i < rawDeps.size(); ++i)
    {
        const AssetId depId = rawDeps[i];
        if (depId == kInvalidAssetId)
        {
            continue;
        }
        if (depId == record.id || wouldCreateCycle(record.id, depId))
        {
            markFailedAndPropagate(record);
            return;
        }

        bool duplicate = false;
        for (USize j = 0u; j < uniqueDeps.size(); ++j)
        {
            if (uniqueDeps[j] == depId)
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
        {
            uniqueDeps.pushBack(depId);
        }
    }

    const AssetId recordId = record.id;
    const StreamPriority recordPriority = record.priority;
    bool anyDepFailed = false;

    for (USize i = 0u; i < uniqueDeps.size(); ++i)
    {
        const AssetId depId = uniqueDeps[i];
        record.dependencies.pushBack(depId);

        const AssetState depState = request(depId, recordPriority);
        AssetRecord* const depRecord = findRecord(depId);
        if (depRecord != nullptr)
        {
            depRecord->dependents.pushBack(recordId);
        }

        if (depState == AssetState::Failed)
        {
            anyDepFailed = true;
        }
    }

    if (anyDepFailed)
    {
        markFailedAndPropagate(record);
        return;
    }

    tryCommit(record);
}

bool AssetStreamer::wouldCreateCycle(const AssetId fromId, const AssetId targetId) const noexcept
{
    gp::Vector<AssetId> stack{};
    gp::Vector<AssetId> visited{};
    stack.pushBack(targetId);

    while (!stack.isEmpty())
    {
        const AssetId current = stack[stack.size() - 1u];
        stack.popBack();

        if (current == fromId)
        {
            return true;
        }

        bool seen = false;
        for (USize i = 0u; i < visited.size(); ++i)
        {
            if (visited[i] == current)
            {
                seen = true;
                break;
            }
        }
        if (seen)
        {
            continue;
        }
        visited.pushBack(current);

        const AssetRecord* const rec = findRecord(current);
        if (rec != nullptr)
        {
            for (USize i = 0u; i < rec->dependencies.size(); ++i)
            {
                stack.pushBack(rec->dependencies[i]);
            }
        }
    }

    return false;
}

void AssetStreamer::tryCommit(AssetRecord& record) noexcept
{
    if (record.state != AssetState::Loading || record.ioStage != IoStage::BlobReady)
    {
        return;
    }

    for (USize i = 0u; i < record.dependencies.size(); ++i)
    {
        const AssetRecord* const dep = findRecord(record.dependencies[i]);
        if (dep == nullptr || dep->state == AssetState::Failed)
        {
            markFailedAndPropagate(record);
            return;
        }
        if (dep->state != AssetState::Loaded)
        {
            return;
        }
    }

    AssetBlobView view{};
    const gp::ConstVectorView<UInt8> blobSpan(record.blobBytes.data(), record.blobBytes.size());
    if (validateAssetBlob(blobSpan, record.type, view) != AssetBlobError::None)
    {
        markFailedAndPropagate(record);
        return;
    }

    UInt64 estimatedBytes = 0u;
    const AssetTypeHandler* const handler = findHandler(record.type);
    if (handler != nullptr && handler->onLoad != nullptr)
    {
        if (!handler->onLoad(record.id, view, estimatedBytes, handler->userData))
        {
            markFailedAndPropagate(record);
            return;
        }
    }

    if (estimatedBytes == 0u)
    {
        estimatedBytes = view.getHeader().totalSize;
    }

    record.residentBytes = estimatedBytes;
    m_residentBytes += estimatedBytes;
    record.state = AssetState::Loaded;
    record.lastUsedTick = ++m_accessClock;
    record.blobBytes.clear();

    const AssetId loadedId = record.id;
    notifyDependentsLoaded(loadedId);
}

void AssetStreamer::notifyDependentsLoaded(const AssetId loadedId) noexcept
{
    const AssetRecord* const loadedRecord = findRecord(loadedId);
    if (loadedRecord == nullptr || loadedRecord->dependents.isEmpty())
    {
        return;
    }

    gp::Vector<AssetId> waitingDependents = loadedRecord->dependents;
    for (USize i = 0u; i < waitingDependents.size(); ++i)
    {
        AssetRecord* const parent = findRecord(waitingDependents[i]);
        if (parent != nullptr && parent->state == AssetState::Loading)
        {
            tryCommit(*parent);
        }
    }
}

void AssetStreamer::markFailedAndPropagate(AssetRecord& record) noexcept
{
    if (record.state == AssetState::Failed)
    {
        return;
    }

    if (record.activeIoHandle != kInvalidAssetIORequestHandle)
    {
        [[maybe_unused]] const bool cancelled = m_ioThread->cancel(record.activeIoHandle);
        record.activeIoHandle = kInvalidAssetIORequestHandle;
    }

    record.state = AssetState::Failed;
    record.blobBytes.clear();

    gp::Vector<AssetId> waitingDependents = record.dependents;
    for (USize i = 0u; i < waitingDependents.size(); ++i)
    {
        AssetRecord* const parent = findRecord(waitingDependents[i]);
        if (parent != nullptr && parent->state == AssetState::Loading)
        {
            markFailedAndPropagate(*parent);
        }
    }
}

void AssetStreamer::detachAndReleaseDependencies(AssetRecord& record) noexcept
{
    gp::Vector<AssetId> deps = std::move(record.dependencies);
    record.dependencies.clear();

    const AssetId selfId = record.id;
    for (USize i = 0u; i < deps.size(); ++i)
    {
        AssetRecord* const dep = findRecord(deps[i]);
        if (dep != nullptr)
        {
            for (USize j = 0u; j < dep->dependents.size(); ++j)
            {
                if (dep->dependents[j] == selfId)
                {
                    const USize last = dep->dependents.size() - 1u;
                    if (j != last)
                    {
                        dep->dependents[j] = dep->dependents[last];
                    }
                    dep->dependents.popBack();
                    break;
                }
            }
        }

        release(deps[i]);
    }
}

void AssetStreamer::unloadLoadedRecord(AssetRecord& record) noexcept
{
    const AssetTypeHandler* const handler = findHandler(record.type);
    if (handler != nullptr && handler->onUnload != nullptr)
    {
        handler->onUnload(record.id, handler->userData);
    }

    if (m_residentBytes >= record.residentBytes)
    {
        m_residentBytes -= record.residentBytes;
    }
    else
    {
        m_residentBytes = 0u;
    }

    record.residentBytes = 0u;
    record.state = AssetState::Unloaded;
    detachAndReleaseDependencies(record);
}

void AssetStreamer::evictToBudget() noexcept
{
    while (m_residentBytes > m_memoryBudgetBytes)
    {
        AssetRecord* oldestVictim = nullptr;
        for (USize i = 0u; i < m_recordList.size(); ++i)
        {
            AssetRecord* const candidate = m_recordList[i];
            if (candidate->state == AssetState::Loaded && candidate->refCount == 0u)
            {
                if (oldestVictim == nullptr || candidate->lastUsedTick < oldestVictim->lastUsedTick)
                {
                    oldestVictim = candidate;
                }
            }
        }

        if (oldestVictim == nullptr)
        {
            break;
        }

        const AssetId victimId = oldestVictim->id;
        unloadLoadedRecord(*oldestVictim);
        destroyRecord(victimId);
    }
}

}   // namespace gp::asset
