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
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <cmath>

namespace gp::renderer
{

PageStreamingManager::PageStreamingManager(const PageStreamingManagerDesc& desc) noexcept
    : m_pagePool(desc.pagePool)
    , m_uploader(desc.uploader)
    , m_maxRequestsPerFrame((desc.maxRequestsPerFrame > 0u) ? desc.maxRequestsPerFrame : 1u)
    , m_maxConcurrentFetches((desc.maxConcurrentFetches > 0u) ? desc.maxConcurrentFetches : 1u)
    , m_fetchCallback(desc.fetchCallback)
    , m_fetchUserData(desc.fetchUserData)
    , m_dependencies((desc.pagePool != nullptr) ? desc.pagePool->getStats().maxVirtualPages : 0u)
{
    if (m_pagePool == nullptr || !m_pagePool->isValid() || m_uploader == nullptr)
    {
        return;
    }

    const UInt32 ringSlotBytes = static_cast<UInt32>(sizeof(PageFeedbackHeader)) +
                                 m_maxRequestsPerFrame * static_cast<UInt32>(sizeof(PageFeedbackEntry));
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    for (UInt32 i = 0u; i < rdg::kMaxFramesInFlight; ++i)
    {
        m_feedbackRing[i].buffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createByteAddress("PageStreaming.FeedbackRing", ringSlotBytes, 4u)
                .addUsage(
                    rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::ShaderResource |
                    rhi::resource::BufferUsageFlags::KeepCPUAccessible
                )
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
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
    for (UInt32 i = 0u; i < rdg::kMaxFramesInFlight; ++i)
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

    UInt32 rootSlot = kInvalidPhysicalPageSlot;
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
    return static_cast<UInt32>(m_frameIndex % rdg::kMaxFramesInFlight);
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

bool PageStreamingManager::submitFeedbackEntries(const gp::ConstVectorView<PageFeedbackEntry> entries) noexcept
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

    PageFeedbackHeader hdr{};
    hdr.requestCount = count;
    hdr.capacity = m_maxRequestsPerFrame;
    hdr.droppedCount = dropped;
    hdr.reserved = 0u;

    const UInt32 totalBytes =
        static_cast<UInt32>(sizeof(PageFeedbackHeader)) + count * static_cast<UInt32>(sizeof(PageFeedbackEntry));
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
            static_cast<UInt8*>(mapped) + sizeof(PageFeedbackHeader), entries.data(), count * sizeof(PageFeedbackEntry)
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
    gp::Vector<PageFeedbackEntry> requests{};
    if (readbackImmediate)
    {
        const UInt32 activeSlot = getActiveFeedbackSlot();
        if (m_feedbackRing[activeSlot].hasPendingData)
        {
            readFeedbackSlot(activeSlot, requests);
        }
    }
    else if (m_frameIndex >= rdg::kMaxFramesInFlight)
    {
        const UInt32 completedSlot =
            static_cast<UInt32>((m_frameIndex - rdg::kMaxFramesInFlight) % rdg::kMaxFramesInFlight);
        if (m_feedbackRing[completedSlot].hasPendingData)
        {
            readFeedbackSlot(completedSlot, requests);
        }
    }
    dispatchFetches(gp::ConstVectorView<PageFeedbackEntry>(requests.data(), requests.size()));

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

void PageStreamingManager::evaluateResidentLodCut(
    const gp::ConstVectorView<rendercore::ClusterGroup> groups,
    const gp::ConstVectorView<UInt32> clusterSourceGroups,
    const gp::ConstVectorView<rendercore::ClusterPageFixupEntry> fixups,
    const UInt32 baseVirtualPageId,
    const math::Vector3<Float32>& cameraPosition,
    const Float32 projScale,
    const Float32 pixelErrorThreshold,
    gp::Vector<UInt32>& outResidentClusters,
    gp::Vector<PageFeedbackEntry>& outMissingPages
) noexcept
{
    outResidentClusters.clear();
    outMissingPages.clear();
    if (!isValid() || groups.isEmpty() || fixups.isEmpty() || clusterSourceGroups.size() != fixups.size())
    {
        return;
    }

    const UInt32 groupCount = static_cast<UInt32>(groups.size());
    const UInt32 clusterCount = static_cast<UInt32>(fixups.size());

    // Build `group -> parentCluster` lookup so any non-resident cluster can walk up to its nearest resident ancestor.
    gp::Vector<UInt32> groupParentCluster(groupCount, kInvalidVirtualPageId);
    for (UInt32 pc = 0u; pc < clusterCount; ++pc)
    {
        const UInt32 childGroup = clusterSourceGroups[pc];
        if (childGroup < groupCount && groupParentCluster[childGroup] == kInvalidVirtualPageId)
        {
            groupParentCluster[childGroup] = pc;
        }
    }

    gp::Vector<bool> emittedCluster(clusterCount, false);
    gp::Vector<bool> requestedLocalPage(m_pagePool->getStats().maxVirtualPages, false);

    const auto evalGroupError = [&cameraPosition, projScale](
                                    const math::Vector3<Float32>& center, const Float32 radius, const Float32 err
                                ) noexcept -> Float32
    {
        const Float32 dx = cameraPosition.x - center.x;
        const Float32 dy = cameraPosition.y - center.y;
        const Float32 dz = cameraPosition.z - center.z;
        const Float32 dist = gp::math::sqrt(dx * dx + dy * dy + dz * dz) - radius;
        return rendercore::computeProjectedClusterError(err, dist, projScale);
    };

    for (UInt32 g = 0u; g < groupCount; ++g)
    {
        const rendercore::ClusterGroup& grp = groups[g];
        const Float32 projParentErr = evalGroupError(grp.parentBoundsCenter, grp.parentBoundsRadius, grp.parentError);
        if (projParentErr <= pixelErrorThreshold)
        {
            continue;
        }

        for (UInt32 i = 0u; i < grp.clusterCount; ++i)
        {
            const UInt32 c = grp.firstCluster + i;
            if (c >= clusterCount)
            {
                continue;
            }
            const UInt32 srcGroup = clusterSourceGroups[c];
            Float32 projSelfErr = 0.0f;
            if (srcGroup != kClusterDagLeafSourceGroup && srcGroup < groupCount)
            {
                const rendercore::ClusterGroup& childGrp = groups[srcGroup];
                projSelfErr =
                    evalGroupError(childGrp.parentBoundsCenter, childGrp.parentBoundsRadius, childGrp.parentError);
            }
            if (projSelfErr > pixelErrorThreshold)
            {
                continue;
            }

            // Cluster `c` is on the desired LOD cut: check residency in `GeometryPagePool`.
            const UInt32 desiredVpId = baseVirtualPageId + fixups[c].pageIndex;
            if (m_pagePool->isPageResident(desiredVpId))
            {
                m_pagePool->touchPage(desiredVpId, m_frameIndex);
                if (!emittedCluster[c])
                {
                    emittedCluster[c] = true;
                    outResidentClusters.pushBack(c);
                }
                continue;
            }

            // Desired page is NOT resident yet: emit feedback request and gracefully fall back to nearest resident
            // ancestor (guaranteed to terminate at pinned Root Page 0).
            if (desiredVpId < requestedLocalPage.size() && !requestedLocalPage[desiredVpId])
            {
                requestedLocalPage[desiredVpId] = true;
                PageFeedbackEntry fb{};
                fb.virtualPageId = desiredVpId;
                // Prioritize coarser LODs slightly higher so parent pages stream in before leaves.
                fb.priority = (static_cast<UInt32>(grp.lodLevel) + 1u) * 1000u +
                              static_cast<UInt32>(gp::math::min(projParentErr, 999.0f));
                outMissingPages.pushBack(fb);
            }

            ++m_totalFallbackSubstitutions;
            UInt32 curCluster = c;
            for (UInt32 depth = 0u; depth < 32u; ++depth)
            {
                const UInt32 curGroup = fixups[curCluster].groupIndex;
                const UInt32 parentCluster =
                    (curGroup < groupCount) ? groupParentCluster[curGroup] : kInvalidVirtualPageId;
                if (parentCluster >= clusterCount)
                {
                    break;
                }
                const UInt32 parentVpId = baseVirtualPageId + fixups[parentCluster].pageIndex;
                if (m_pagePool->isPageResident(parentVpId))
                {
                    m_pagePool->touchPage(parentVpId, m_frameIndex);
                    if (!emittedCluster[parentCluster])
                    {
                        emittedCluster[parentCluster] = true;
                        outResidentClusters.pushBack(parentCluster);
                    }
                    break;
                }
                curCluster = parentCluster;
            }
        }
    }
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
    stats.totalFallbackSubstitutions = m_totalFallbackSubstitutions;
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

void PageStreamingManager::readFeedbackSlot(const UInt32 slotIdx, gp::Vector<PageFeedbackEntry>& outRequests) noexcept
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
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const UInt32 totalBytes = static_cast<UInt32>(sizeof(PageFeedbackHeader)) +
                                  m_maxRequestsPerFrame * static_cast<UInt32>(sizeof(PageFeedbackEntry));
        void* const mapped = cmdList.lockBuffer(buf, 0u, totalBytes, rhi::resource::ResourceLockMode::ReadOnly);
        if (mapped == nullptr)
        {
            return;
        }

        PageFeedbackHeader hdr{};
        gp::memory::copyMemory(&hdr, mapped, sizeof(hdr));
        const UInt32 count = (hdr.requestCount <= m_maxRequestsPerFrame) ? hdr.requestCount : m_maxRequestsPerFrame;
        outRequests.resize(count);
        if (count > 0u)
        {
            gp::memory::copyMemory(
                outRequests.data(),
                static_cast<const UInt8*>(mapped) + sizeof(PageFeedbackHeader),
                count * sizeof(PageFeedbackEntry)
            );
        }
        cmdList.unlockBuffer(buf);
    }

    m_feedbackRing[slotIdx].hasPendingData = false;
    resetFeedbackSlot(slotIdx);
    m_totalFeedbackRequests += outRequests.size();
}

void PageStreamingManager::dispatchFetches(const gp::ConstVectorView<PageFeedbackEntry> requests) noexcept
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

    gp::Vector<PageFeedbackEntry> ordered;
    ordered.reserve(priorities.size());
    for (auto it = priorities.begin(); it != priorities.end(); ++it)
    {
        ordered.pushBack(PageFeedbackEntry{ it->first, it->second });
    }
    ordered.sort(
        [](const PageFeedbackEntry& a, const PageFeedbackEntry& b) noexcept -> bool
    {
        return (a.priority != b.priority) ? (a.priority < b.priority) : (a.virtualPageId < b.virtualPageId);
    }
    );

    // Touch requested resident pages lowest priority first: the most urgent end most recently used, so eviction takes
    // the lowest-priority, least-recently-requested page first.
    for (const PageFeedbackEntry& req: ordered)
    {
        m_pagePool->touchPage(req.virtualPageId, m_frameIndex);
    }

    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it)
    {
        if (static_cast<UInt32>(m_inFlightFetches.size()) >= m_maxConcurrentFetches)
        {
            break;
        }
        const UInt32 vpId = it->virtualPageId;
        const PageResidencyEntry res = m_pagePool->getResidencyEntry(vpId);
        if ((res.flags & (PageResidencyFlags::Resident | PageResidencyFlags::PendingUpload)) !=
                PageResidencyFlags::None ||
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
        if (m_fetchCallback != nullptr)
        {
            m_fetchCallback(vpId, *key, it->priority, m_fetchUserData);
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
        const PageResidencyEntry res = m_pagePool->getResidencyEntry(item.virtualPageId);
        if ((res.flags & (PageResidencyFlags::Resident | PageResidencyFlags::PendingUpload)) !=
                PageResidencyFlags::None ||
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

    UInt32 physicalSlot = kInvalidPhysicalPageSlot;
    PageEvictionRecord evicted{};
    if (!m_pagePool->allocatePage(item.virtualPageId, key, false, m_frameIndex, physicalSlot, &evicted))
    {
        for (USize i = 0u; i < parents.size(); ++i)
        {
            m_pagePool->removeResidentDependent(parents[i]);
        }
        return false;
    }
    if (evicted.virtualPageId != kInvalidVirtualPageId)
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
    PageFeedbackHeader hdr{};
    hdr.requestCount = 0u;
    hdr.capacity = m_maxRequestsPerFrame;
    hdr.droppedCount = 0u;
    hdr.reserved = 0u;

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped =
        cmdList.lockBuffer(buf, 0u, static_cast<UInt32>(sizeof(hdr)), rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped != nullptr)
    {
        gp::memory::copyMemory(mapped, &hdr, sizeof(hdr));
        cmdList.unlockBuffer(buf);
    }
}

}   // namespace gp::renderer
