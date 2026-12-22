// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "sync/SyncEnums.hpp"
#include "threading/sync/UniqueLock.hpp"

namespace gp::renderer
{

PageStreamingManager::PageStreamingManager(const PageStreamingManagerDesc& desc) noexcept
    : m_pagePool(desc.pagePool)
    , m_uploader(desc.uploader)
    , m_maxRequestsPerFrame((desc.maxRequestsPerFrame > 0u) ? desc.maxRequestsPerFrame : 1u)
    , m_maxConcurrentFetches((desc.maxConcurrentFetches > 0u) ? desc.maxConcurrentFetches : 1u)
    , m_fetchCallback(desc.fetchCallback)
    , m_fetchBatchCallback(desc.fetchBatchCallback)
    , m_fetchUserData(desc.fetchUserData)
    , m_dependencies((desc.pagePool != nullptr) ? desc.pagePool->getStats().maxVirtualPages : 0u)
{
    if (m_pagePool == nullptr || !m_pagePool->isValid() || m_uploader == nullptr)
    {
        return;
    }

    m_dedupMaskWordCount = rendercore::getPageFeedbackDedupMaskWordCount(m_pagePool->getStats().maxVirtualPages);
    const UInt32 ringSlotBytes = rendercore::getPageFeedbackSlotBytes(m_maxRequestsPerFrame, m_dedupMaskWordCount);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    for (UInt32 i = 0u; i < kFeedbackSlotCount; ++i)
    {
        m_feedbackRing[i].buffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createByteAddress("PageStreaming.FeedbackRing", ringSlotBytes, 4u)
                .addUsage(
                    rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::ShaderResource |
                    rhi::resource::BufferUsageFlags::KeepCPUAccessible
                )
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
        static_cast<void>(m_feedbackRing[i].readback.initialize("PageStreaming.FeedbackReadback"));
        m_feedbackRing[i].hasPendingData = false;
        if (m_feedbackRing[i].buffer.isValid())
        {
            resetFeedbackSlot(i);
        }
    }
}

PageStreamingManager::~PageStreamingManager() noexcept
{
    m_inFlightUploads.clear();
    m_inFlightFetches.clear();
    m_virtualPageKeys.clear();
}

bool PageStreamingManager::isValid() const noexcept
{
    if (m_pagePool == nullptr || !m_pagePool->isValid() || m_uploader == nullptr)
    {
        return false;
    }
    for (UInt32 i = 0u; i < kFeedbackSlotCount; ++i)
    {
        if (!m_feedbackRing[i].buffer.isValid())
        {
            return false;
        }
    }
    return true;
}

bool PageStreamingManager::registerMesh(
    const UInt32 meshId, const UInt32 pageCount, VirtualPageRange& outRange, const PageDependencyDesc& dependencies
) noexcept
{
    if (!isValid() || !m_pagePool->registerMeshPages(pageCount, outRange))
    {
        return false;
    }
    if (!m_dependencies.registerMesh(outRange, dependencies))
    {
        m_pagePool->unregisterMeshPages(outRange);
        return false;
    }
    for (UInt32 i = 0u; i < pageCount; ++i)
    {
        m_virtualPageKeys.insert(outRange.baseVirtualPageId + i, PageKey{ meshId, i });
    }
    return true;
}

void PageStreamingManager::unregisterMesh(VirtualPageRange& range) noexcept
{
    if (!isValid() || !range.isValid())
    {
        return;
    }
    const UInt32 firstVpId = range.baseVirtualPageId;
    const UInt32 endVpId = range.baseVirtualPageId + range.pageCount;
    for (UInt32 vpId = firstVpId; vpId < endVpId; ++vpId)
    {
        static_cast<void>(m_virtualPageKeys.remove(vpId));
        static_cast<void>(m_inFlightFetches.remove(vpId));
        static_cast<void>(m_fetchRetries.remove(vpId));
    }
    gp::Vector<DecodedPageItem> keptPages{};
    for (USize i = 0u; i < m_waitingPages.size(); ++i)
    {
        if (m_waitingPages[i].virtualPageId < firstVpId || m_waitingPages[i].virtualPageId >= endVpId)
        {
            keptPages.pushBack(std::move(m_waitingPages[i]));
        }
    }
    m_waitingPages = std::move(keptPages);

    // Freeing the slots also resets their dependent counts, so no per-page unpinning is needed.
    m_dependencies.unregisterMesh(range);
    m_pagePool->unregisterMeshPages(range);
}

bool PageStreamingManager::installRootPage(
    const UInt32 rootVirtualPageId, const gp::ConstVectorView<UInt8> rootPageBytes
) noexcept
{
    if (!isValid())
    {
        return false;
    }
    const auto it = m_virtualPageKeys.find(rootVirtualPageId);
    const PageKey key = (it != m_virtualPageKeys.end()) ? it->second : PageKey{ 0u, 0u };

    UInt32 rootSlot = rendercore::kInvalidPhysicalPageSlot;
    if (!m_pagePool->allocatePage(rootVirtualPageId, key, true, m_frameIndex, rootSlot))
    {
        return false;
    }
    if (!m_pagePool->writePageData(rootSlot, rootPageBytes))
    {
        return false;
    }
    m_dependencies.onPageResident(rootVirtualPageId);
    return m_pagePool->syncResidencyTableToGpu();
}

rhi::resource::Buffer* PageStreamingManager::getActiveFeedbackBuffer() const noexcept
{
    return m_feedbackRing[getActiveFeedbackSlot()].buffer.get();
}

UInt32 PageStreamingManager::getActiveFeedbackSlot() const noexcept
{
    return static_cast<UInt32>(m_frameIndex % kFeedbackSlotCount);
}

void PageStreamingManager::markFeedbackSlotActive() noexcept
{
    if (!isValid())
    {
        return;
    }
    const UInt32 slotIdx = getActiveFeedbackSlot();
    m_feedbackRing[slotIdx].hasCpuMirror = false;
    m_feedbackRing[slotIdx].hasPendingData = true;
}

void PageStreamingManager::enqueueFeedbackReadback(
    gp::rdg::RDGBuilder& builder, const gp::rdg::RDGBufferHandle feedback
) noexcept
{
    if (!isValid())
    {
        return;
    }
    FeedbackSlot& slot = m_feedbackRing[getActiveFeedbackSlot()];
    slot.hasStagingCopy = slot.readback.enqueue(builder, feedback, 0u, getFeedbackReadbackBytes()).isValid();
}

UInt32 PageStreamingManager::getFeedbackReadbackBytes() const noexcept
{
    return static_cast<UInt32>(sizeof(rendercore::PageFeedbackHeader)) +
           m_maxRequestsPerFrame * static_cast<UInt32>(sizeof(rendercore::PageFeedbackEntry));
}

bool PageStreamingManager::submitFeedbackEntries(
    const gp::ConstVectorView<rendercore::PageFeedbackEntry> entries
) noexcept
{
    if (!isValid())
    {
        return false;
    }
    const UInt32 slotIdx = getActiveFeedbackSlot();
    rhi::resource::Buffer* const buf = m_feedbackRing[slotIdx].buffer.get();
    if (buf == nullptr)
    {
        return false;
    }

    const UInt32 count =
        (entries.size() <= m_maxRequestsPerFrame) ? static_cast<UInt32>(entries.size()) : m_maxRequestsPerFrame;
    const UInt32 dropped =
        (entries.size() > m_maxRequestsPerFrame) ? static_cast<UInt32>(entries.size() - m_maxRequestsPerFrame) : 0u;

    rendercore::PageFeedbackHeader hdr{};
    hdr.requestCount = count;
    hdr.capacity = m_maxRequestsPerFrame;
    hdr.droppedCount = dropped;
    hdr.dedupMaskWordCount = m_dedupMaskWordCount;

    const UInt32 totalBytes = static_cast<UInt32>(sizeof(rendercore::PageFeedbackHeader)) +
                              count * static_cast<UInt32>(sizeof(rendercore::PageFeedbackEntry));
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped = cmdList.lockBuffer(buf, 0u, totalBytes, rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(mapped, &hdr, sizeof(hdr));
    if (count > 0u)
    {
        gp::memory::copyMemory(
            static_cast<UInt8*>(mapped) + sizeof(rendercore::PageFeedbackHeader),
            entries.data(),
            count * sizeof(rendercore::PageFeedbackEntry)
        );
    }
    cmdList.unlockBuffer(buf);
    m_feedbackRing[slotIdx].cpuMirror.clear();
    if (count > 0u)
    {
        m_feedbackRing[slotIdx].cpuMirror.append(entries.data(), count);
    }
    m_feedbackRing[slotIdx].hasCpuMirror = true;
    m_feedbackRing[slotIdx].hasPendingData = true;
    return true;
}

void PageStreamingManager::submitDecodedPage(const UInt32 virtualPageId, gp::Vector<UInt8> decodedBytes) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_decodedMutex);
    DecodedPageItem item{};
    item.virtualPageId = virtualPageId;
    item.bytes = std::move(decodedBytes);
    m_decodedQueue.pushBack(std::move(item));
}

void PageStreamingManager::onFetchFailed(const UInt32 virtualPageId) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_decodedMutex);
    DecodedPageItem item{};
    item.virtualPageId = virtualPageId;
    item.failed = true;
    m_decodedQueue.pushBack(std::move(item));
}

bool PageStreamingManager::isGroupLoaded(const UInt32 baseVirtualPageId, const UInt32 groupIndex) const noexcept
{
    return m_dependencies.isGroupLoaded(baseVirtualPageId, groupIndex);
}

void PageStreamingManager::update(const bool readbackImmediate, const bool flushUploader) noexcept
{
    if (!isValid())
    {
        return;
    }

    // 1. Read back the completed GPU feedback ring slot (deferred by `kMaxFramesInFlight` frames for zero GPU stall)
    //    and dispatch fetches: new requests plus retries that came due.
    gp::Vector<rendercore::PageFeedbackEntry> requests{};
    if (readbackImmediate)
    {
        const UInt32 activeSlot = getActiveFeedbackSlot();
        if (m_feedbackRing[activeSlot].hasPendingData)
        {
            readFeedbackSlot(activeSlot, true, requests);
        }
    }
    else if (m_frameIndex >= rdg::kMaxFramesInFlight)
    {
        const UInt32 completedSlot = static_cast<UInt32>((m_frameIndex - rdg::kMaxFramesInFlight) % kFeedbackSlotCount);
        if (m_feedbackRing[completedSlot].hasPendingData)
        {
            readFeedbackSlot(completedSlot, false, requests);
        }
    }
    dispatchFetches(gp::ConstVectorView<rendercore::PageFeedbackEntry>(requests.data(), requests.size()));

    // 2. Collect worker results, then install every decoded page whose parent pages are resident.
    drainCompletedFetches();
    installWaitingPages();

    // 3. Flush budgeted transfers (unless caller drives `GpuUploader`), retire completed transfers, and sync GPU
    // residency table.
    if (flushUploader)
    {
        m_uploader->flushFrame();
        m_uploader->advanceFrame();
    }
    static_cast<void>(m_pagePool->syncResidencyTableToGpu());

    ++m_frameIndex;
}

PageStreamingStats PageStreamingManager::getStats() const noexcept
{
    PageStreamingStats stats{};
    stats.frameIndex = m_frameIndex;
    stats.pendingFetchCount = static_cast<UInt32>(m_inFlightFetches.size());
    stats.pendingUploadCount = static_cast<UInt32>(m_inFlightUploads.size());
    stats.waitingInstallCount = static_cast<UInt32>(m_waitingPages.size());
    for (auto it = m_fetchRetries.begin(); it != m_fetchRetries.end(); ++it)
    {
        stats.abandonedPageCount += it->second.hasGivenUp ? 1u : 0u;
    }
    stats.totalFetchFailures = m_totalFetchFailures;
    stats.totalFeedbackRequests = m_totalFeedbackRequests;
    stats.totalPagesStreamed = m_totalPagesStreamed;
    return stats;
}

void PageStreamingManager::onUploadTicketComplete(const UploadTicket ticket, void* const userData) noexcept
{
    PageStreamingManager* const self = static_cast<PageStreamingManager*>(userData);
    if (self == nullptr)
    {
        return;
    }
    const auto it = self->m_inFlightUploads.find(ticket);
    if (it == self->m_inFlightUploads.end())
    {
        return;
    }
    const InFlightPageUpload copy = it->second;
    static_cast<void>(self->m_inFlightUploads.remove(ticket));

    self->m_pagePool->markPageUploadComplete(copy.virtualPageId, copy.byteSize);
    if (self->m_pagePool->isPageResident(copy.virtualPageId))
    {
        self->m_dependencies.onPageResident(copy.virtualPageId);
    }
    ++self->m_totalPagesStreamed;
}

void PageStreamingManager::readFeedbackSlot(
    const UInt32 slotIdx, const bool isImmediate, gp::Vector<rendercore::PageFeedbackEntry>& outRequests
) noexcept
{
    outRequests.clear();
    rhi::resource::Buffer* const buf = m_feedbackRing[slotIdx].buffer.get();
    if (buf == nullptr)
    {
        return;
    }

    if (m_feedbackRing[slotIdx].hasCpuMirror)
    {
        outRequests = std::move(m_feedbackRing[slotIdx].cpuMirror);
        m_feedbackRing[slotIdx].cpuMirror.clear();
        m_feedbackRing[slotIdx].hasCpuMirror = false;
    }
    else
    {
        m_feedbackScratch.resize(getFeedbackReadbackBytes());
        const gp::VectorView<UInt8> bytes(m_feedbackScratch.data(), m_feedbackScratch.size());
        bool isRead = false;
        if (m_feedbackRing[slotIdx].hasStagingCopy && !isImmediate)
        {
            isRead = m_feedbackRing[slotIdx].readback.read(bytes);
        }
        else
        {
            // Blocks until the GPU is idle: tests and tools only.
            rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
            const void* const mapped = cmdList.lockBuffer(
                buf, 0u, static_cast<UInt32>(bytes.size()), rhi::resource::ResourceLockMode::ReadOnly
            );
            if (mapped != nullptr)
            {
                gp::memory::copyMemory(bytes.data(), mapped, bytes.size());
                cmdList.unlockBuffer(buf);
                isRead = true;
            }
        }

        if (isRead)
        {
            rendercore::PageFeedbackHeader hdr{};
            gp::memory::copyMemory(&hdr, bytes.data(), sizeof(hdr));
            const UInt32 count = (hdr.requestCount <= m_maxRequestsPerFrame) ? hdr.requestCount : m_maxRequestsPerFrame;
            outRequests.resize(count);
            if (count > 0u)
            {
                gp::memory::copyMemory(
                    outRequests.data(),
                    bytes.data() + sizeof(rendercore::PageFeedbackHeader),
                    count * sizeof(rendercore::PageFeedbackEntry)
                );
            }
        }
    }

    m_feedbackRing[slotIdx].hasStagingCopy = false;
    m_feedbackRing[slotIdx].hasPendingData = false;
    resetFeedbackSlot(slotIdx);
    m_totalFeedbackRequests += outRequests.size();
}

void PageStreamingManager::dispatchFetches(const gp::ConstVectorView<rendercore::PageFeedbackEntry> requests) noexcept
{
    // Every request lifts its parents to `priority + 1` and its sibling parts to `priority`.
    gp::Map<UInt32, UInt32> priorities{};
    for (USize i = 0u; i < requests.size(); ++i)
    {
        if (m_virtualPageKeys.contains(requests[i].virtualPageId))
        {
            m_dependencies.addRequest(requests[i].virtualPageId, requests[i].priority, priorities);
        }
    }
    for (auto it = m_fetchRetries.begin(); it != m_fetchRetries.end(); ++it)
    {
        const FetchRetryState& retry = it->second;
        if (!retry.hasGivenUp && retry.retryFrame <= m_frameIndex)
        {
            UInt32& priority = priorities[it->first];
            priority = gp::math::max(priority, retry.priority);
        }
    }

    gp::Vector<rendercore::PageFeedbackEntry> ordered;
    ordered.reserve(priorities.size());
    for (auto it = priorities.begin(); it != priorities.end(); ++it)
    {
        ordered.pushBack(rendercore::PageFeedbackEntry{ it->first, it->second });
    }
    ordered.sort(
        [](const rendercore::PageFeedbackEntry& a, const rendercore::PageFeedbackEntry& b) noexcept -> bool
    {
        return (a.priority != b.priority) ? (a.priority < b.priority) : (a.virtualPageId < b.virtualPageId);
    }
    );

    // Touch requested resident pages lowest priority first: the most urgent end most recently used, so eviction takes
    // the lowest-priority, least-recently-requested page first.
    for (const rendercore::PageFeedbackEntry& req: ordered)
    {
        m_pagePool->touchPage(req.virtualPageId, m_frameIndex);
    }

    gp::Vector<PageFetchRequest> scheduled{};
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it)
    {
        if (static_cast<UInt32>(m_inFlightFetches.size()) >= m_maxConcurrentFetches)
        {
            break;
        }
        const UInt32 vpId = it->virtualPageId;
        const rendercore::PageResidencyEntry res = m_pagePool->getResidencyEntry(vpId);
        if ((res.flags & (rendercore::PageResidencyFlags::Resident | rendercore::PageResidencyFlags::PendingUpload)) !=
                rendercore::PageResidencyFlags::None ||
            m_inFlightFetches.contains(vpId) || isPageWaiting(vpId))
        {
            continue;
        }
        FetchRetryState* const retry = m_fetchRetries.findPtr(vpId);
        if (retry != nullptr)
        {
            if (retry->hasGivenUp || retry->retryFrame > m_frameIndex)
            {
                continue;
            }
            retry->priority = it->priority;
        }
        const PageKey* const key = m_virtualPageKeys.findPtr(vpId);
        if (key == nullptr)
        {
            continue;
        }
        m_inFlightFetches.insert(vpId, true);
        PageFetchRequest fetchReq{};
        fetchReq.virtualPageId = vpId;
        fetchReq.key = *key;
        fetchReq.priority = it->priority;
        scheduled.pushBack(fetchReq);
    }

    if (scheduled.isEmpty())
    {
        return;
    }

    if (m_fetchBatchCallback != nullptr)
    {
        m_fetchBatchCallback(
            gp::ConstVectorView<PageFetchRequest>(scheduled.data(), scheduled.size()), m_fetchUserData
        );
    }
    else if (m_fetchCallback != nullptr)
    {
        for (const PageFetchRequest& fetchReq: scheduled)
        {
            m_fetchCallback(fetchReq.virtualPageId, fetchReq.key, fetchReq.priority, m_fetchUserData);
        }
    }
}

void PageStreamingManager::drainCompletedFetches() noexcept
{
    gp::Vector<DecodedPageItem> completed{};
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_decodedMutex);
        completed = std::move(m_decodedQueue);
        m_decodedQueue.clear();
    }

    const UInt32 slotBytes = m_pagePool->getStats().pageSlotBytes;
    for (USize i = 0u; i < completed.size(); ++i)
    {
        DecodedPageItem& item = completed[i];
        static_cast<void>(m_inFlightFetches.remove(item.virtualPageId));
        if (!m_virtualPageKeys.contains(item.virtualPageId))
        {
            continue;   // Mesh unregistered while the fetch was in flight.
        }
        if (item.failed || item.bytes.isEmpty() || item.bytes.size() > slotBytes)
        {
            handleFetchFailure(item.virtualPageId);
            continue;
        }
        const rendercore::PageResidencyEntry res = m_pagePool->getResidencyEntry(item.virtualPageId);
        if ((res.flags & (rendercore::PageResidencyFlags::Resident | rendercore::PageResidencyFlags::PendingUpload)) !=
                rendercore::PageResidencyFlags::None ||
            isPageWaiting(item.virtualPageId))
        {
            continue;   // Duplicate delivery.
        }
        m_waitingPages.pushBack(std::move(item));
    }
}

void PageStreamingManager::installWaitingPages() noexcept
{
    gp::Vector<DecodedPageItem> stillWaiting{};
    for (USize i = 0u; i < m_waitingPages.size(); ++i)
    {
        DecodedPageItem& item = m_waitingPages[i];
        const PageKey* const key = m_virtualPageKeys.findPtr(item.virtualPageId);
        if (key == nullptr)
        {
            continue;
        }

        bool areParentsResident = true;
        const gp::ConstVectorView<UInt32> parents = m_dependencies.getParentDependencies(item.virtualPageId);
        for (USize p = 0u; p < parents.size() && areParentsResident; ++p)
        {
            areParentsResident = m_pagePool->isPageResident(parents[p]);
        }
        if (!areParentsResident || !installPage(item, *key))
        {
            stillWaiting.pushBack(std::move(item));
        }
    }

    // Bounded memory: drop the newest overflow. GPU feedback requests those pages again once their parents are in.
    while (stillWaiting.size() > m_maxConcurrentFetches)
    {
        stillWaiting.popBack();
    }
    m_waitingPages = std::move(stillWaiting);
}

bool PageStreamingManager::installPage(const DecodedPageItem& item, const PageKey key) noexcept
{
    // Pin the parents before allocating, so the eviction inside `allocatePage` cannot take one of them.
    const gp::ConstVectorView<UInt32> parents = m_dependencies.getParentDependencies(item.virtualPageId);
    for (USize i = 0u; i < parents.size(); ++i)
    {
        m_pagePool->addResidentDependent(parents[i]);
    }

    UInt32 physicalSlot = rendercore::kInvalidPhysicalPageSlot;
    PageEvictionRecord evicted{};
    if (!m_pagePool->allocatePage(item.virtualPageId, key, false, m_frameIndex, physicalSlot, &evicted))
    {
        for (USize i = 0u; i < parents.size(); ++i)
        {
            m_pagePool->removeResidentDependent(parents[i]);
        }
        return false;
    }
    if (evicted.virtualPageId != rendercore::kInvalidVirtualPageId)
    {
        releasePageDependencies(evicted.virtualPageId);
    }

    // Keep the physical slot reserved while `GpuUploader` transfers bytes; GPU continues using resident parent LOD.
    m_pagePool->markPagePendingUpload(item.virtualPageId);

    const UInt64 dstOffset = static_cast<UInt64>(physicalSlot) * m_pagePool->getStats().pageSlotBytes;
    const UploadTicket ticket = m_uploader->enqueueBuffer(
        m_pagePool->getPageBuffer(),
        dstOffset,
        gp::ConstVectorView<UInt8>(item.bytes.data(), item.bytes.size()),
        rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        &PageStreamingManager::onUploadTicketComplete,
        this
    );
    if (ticket == kInvalidUploadTicket)
    {
        releasePageDependencies(item.virtualPageId);
        m_pagePool->freePage(item.virtualPageId);
        return false;
    }

    InFlightPageUpload uploadRecord{};
    uploadRecord.virtualPageId = item.virtualPageId;
    uploadRecord.byteSize = static_cast<UInt32>(item.bytes.size());
    m_inFlightUploads.insert(ticket, uploadRecord);
    static_cast<void>(m_fetchRetries.remove(item.virtualPageId));
    return true;
}

void PageStreamingManager::releasePageDependencies(const UInt32 virtualPageId) noexcept
{
    const gp::ConstVectorView<UInt32> parents = m_dependencies.getParentDependencies(virtualPageId);
    for (USize i = 0u; i < parents.size(); ++i)
    {
        m_pagePool->removeResidentDependent(parents[i]);
    }
    m_dependencies.onPageReleased(virtualPageId);
}

void PageStreamingManager::handleFetchFailure(const UInt32 virtualPageId) noexcept
{
    ++m_totalFetchFailures;
    FetchRetryState* retry = m_fetchRetries.findPtr(virtualPageId);
    if (retry == nullptr)
    {
        m_fetchRetries.insert(virtualPageId, FetchRetryState{});
        retry = m_fetchRetries.findPtr(virtualPageId);
    }
    if (retry == nullptr || retry->hasGivenUp)
    {
        return;
    }

    ++retry->attempts;
    if (retry->attempts >= kPageFetchMaxAttempts)
    {
        retry->hasGivenUp = true;
        const PageKey* const key = m_virtualPageKeys.findPtr(virtualPageId);
        GP_LOG_WARNING(
            LogRenderer,
            "Virtual geometry page {} (mesh {}, page {}) failed to stream {} times; giving up.",
            virtualPageId,
            (key != nullptr) ? key->meshId : 0u,
            (key != nullptr) ? key->localPageIndex : 0u,
            retry->attempts
        );
        return;
    }
    const UInt32 delayFrames = gp::math::min(1u << retry->attempts, kPageFetchMaxRetryDelayFrames);
    retry->retryFrame = m_frameIndex + delayFrames;
}

bool PageStreamingManager::isPageWaiting(const UInt32 virtualPageId) const noexcept
{
    for (USize i = 0u; i < m_waitingPages.size(); ++i)
    {
        if (m_waitingPages[i].virtualPageId == virtualPageId)
        {
            return true;
        }
    }
    return false;
}

void PageStreamingManager::resetFeedbackSlot(const UInt32 slotIdx) noexcept
{
    rhi::resource::Buffer* const buf = m_feedbackRing[slotIdx].buffer.get();
    if (buf == nullptr)
    {
        return;
    }
    rendercore::PageFeedbackHeader hdr{};
    hdr.requestCount = 0u;
    hdr.capacity = m_maxRequestsPerFrame;
    hdr.droppedCount = 0u;
    hdr.dedupMaskWordCount = m_dedupMaskWordCount;

    // The slot is recycled only after the GPU frame that wrote it retired (deferred readback), so the CPU can clear
    // the dedup mask here instead of spending a clear dispatch every frame.
    const UInt32 maskByteOffset = rendercore::getPageFeedbackDedupMaskByteOffset(m_maxRequestsPerFrame);
    const UInt32 slotBytes = rendercore::getPageFeedbackSlotBytes(m_maxRequestsPerFrame, m_dedupMaskWordCount);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped = cmdList.lockBuffer(buf, 0u, slotBytes, rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped != nullptr)
    {
        gp::memory::copyMemory(mapped, &hdr, sizeof(hdr));
        gp::memory::setMemory(static_cast<UInt8*>(mapped) + maskByteOffset, 0, slotBytes - maskByteOffset);
        cmdList.unlockBuffer(buf);
    }
}

}   // namespace gp::renderer
