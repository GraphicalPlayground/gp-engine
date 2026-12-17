// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/RHIGlobals.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGReservedBuffer.hpp"
#include "sync/SyncEnums.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::renderer
{

GeometryPagePool::GeometryPagePool(const PagePoolDesc& desc) noexcept
{
    if (desc.pageSlotBytes < kMinPagePoolSlotBytes || desc.pageSlotBytes > rendercore::kClusterPageMaxBytes ||
        (desc.pageSlotBytes % rendercore::kClusterPageSectionAlignment) != 0u || desc.maxPhysicalPages == 0u ||
        desc.maxVirtualPages == 0u)
    {
        return;
    }

    const UInt64 pageBufferBytes = static_cast<UInt64>(desc.maxPhysicalPages) * desc.pageSlotBytes;
    const UInt64 residencyBufferBytes =
        static_cast<UInt64>(desc.maxVirtualPages) * sizeof(rendercore::PageResidencyEntry);
    if (pageBufferBytes > gp::NumericLimits<UInt32>::max() || residencyBufferBytes > gp::NumericLimits<UInt32>::max())
    {
        return;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::resource::BufferUsageFlags bdaFlag = rhi::getRHIGlobals().supportsBufferDeviceAddress
                                                        ? rhi::resource::BufferUsageFlags::ShaderDeviceAddress
                                                        : rhi::resource::BufferUsageFlags::None;
    const rhi::resource::BufferUsageFlags commonFlags =
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::Static | bdaFlag;

    // Slots are handed out lowest first, so a sparse page buffer only backs the slots streaming has reached.
    const rhi::resource::BufferUsageFlags reservedFlag = rdg::isReservedBufferSupported()
                                                             ? rhi::resource::BufferUsageFlags::ReservedResource
                                                             : rhi::resource::BufferUsageFlags::None;
    m_pageBuffer = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::createByteAddress(
            "GeometryPagePool.Pages", static_cast<UInt32>(pageBufferBytes), 4u
        )
            .addUsage(commonFlags | reservedFlag)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel)
    );
    m_residencyBuffer = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::createStructured(
            "GeometryPagePool.ResidencyTable",
            static_cast<UInt32>(residencyBufferBytes),
            static_cast<UInt32>(sizeof(rendercore::PageResidencyEntry))
        )
            .addUsage(commonFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel)
    );
    if (!m_pageBuffer.isValid() || !m_residencyBuffer.isValid())
    {
        m_pageBuffer.reset();
        m_residencyBuffer.reset();
        return;
    }

    m_committedPageBytes = (reservedFlag == rhi::resource::BufferUsageFlags::None) ? pageBufferBytes : 0u;
    m_pageSlotBytes = desc.pageSlotBytes;
    m_maxPhysicalPages = desc.maxPhysicalPages;
    m_maxVirtualPages = desc.maxVirtualPages;

    const UInt32 allocLimit = (desc.maxMeshRegistrations > 0u) ? desc.maxMeshRegistrations : 1u;
    m_virtualPageAllocator = gp::makeUnique<memory::OffsetAllocator>(m_maxVirtualPages, allocLimit);

    m_slots.resize(m_maxPhysicalPages);
    m_freeSlots.reserve(m_maxPhysicalPages);
    // Push in reverse so slot 0 is popped first (deterministic slot order).
    for (UInt32 i = m_maxPhysicalPages; i > 0u; --i)
    {
        m_freeSlots.pushBack(i - 1u);
    }

    m_residencyCpu.resize(m_maxVirtualPages);
    m_dirtyMinVirtualPage = 0u;
    m_dirtyMaxVirtualPage = m_maxVirtualPages - 1u;
    static_cast<void>(syncResidencyTableToGpu());
}

GeometryPagePool::~GeometryPagePool() noexcept = default;

bool GeometryPagePool::isValid() const noexcept
{
    return m_pageBuffer.isValid() && m_residencyBuffer.isValid() && (m_virtualPageAllocator != nullptr);
}

bool GeometryPagePool::registerMeshPages(const UInt32 pageCount, VirtualPageRange& outRange) noexcept
{
    outRange = VirtualPageRange{};
    if (!isValid() || pageCount == 0u)
    {
        return false;
    }

    const memory::OffsetAllocation alloc = m_virtualPageAllocator->allocate(pageCount);
    if (!alloc.isValid())
    {
        return false;
    }

    outRange.baseVirtualPageId = alloc.offset;
    outRange.pageCount = pageCount;
    outRange.allocation = alloc;
    m_registeredVirtualPages += pageCount;

    for (UInt32 i = 0u; i < pageCount; ++i)
    {
        const UInt32 vpId = alloc.offset + i;
        m_residencyCpu[vpId] = rendercore::PageResidencyEntry{};
        markResidencyDirty(vpId);
    }
    return true;
}

void GeometryPagePool::unregisterMeshPages(VirtualPageRange& range) noexcept
{
    if (!isValid() || !range.isValid())
    {
        return;
    }

    for (UInt32 i = 0u; i < range.pageCount; ++i)
    {
        freePage(range.baseVirtualPageId + i);
    }
    m_virtualPageAllocator->free(range.allocation);
    if (m_registeredVirtualPages >= range.pageCount)
    {
        m_registeredVirtualPages -= range.pageCount;
    }
    else
    {
        m_registeredVirtualPages = 0u;
    }
    range = VirtualPageRange{};
}

bool GeometryPagePool::allocatePage(
    const UInt32 virtualPageId,
    const PageKey key,
    const bool pinned,
    const UInt64 frameIndex,
    UInt32& outPhysicalSlot,
    PageEvictionRecord* const outEvicted
) noexcept
{
    outPhysicalSlot = rendercore::kInvalidPhysicalPageSlot;
    if (outEvicted != nullptr)
    {
        *outEvicted = PageEvictionRecord{};
    }
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return false;
    }

    // Already resident or pending upload: promote in LRU and update pin state if requested.
    rendercore::PageResidencyEntry& existing = m_residencyCpu[virtualPageId];
    if (((existing.flags & (rendercore::PageResidencyFlags::Resident |
                            rendercore::PageResidencyFlags::PendingUpload)) != rendercore::PageResidencyFlags::None) &&
        existing.physicalSlot < m_maxPhysicalPages)
    {
        const UInt32 slotIdx = existing.physicalSlot;
        PhysicalSlot& slot = m_slots[slotIdx];
        slot.lastUsedFrame = frameIndex;
        if (pinned && !slot.pinned)
        {
            lruRemove(slotIdx);
            slot.pinned = true;
            ++m_pinnedPhysicalPages;
            existing.flags |= rendercore::PageResidencyFlags::Pinned;
            markResidencyDirty(virtualPageId);
        }
        else
        {
            lruRelink(slotIdx);
        }
        outPhysicalSlot = slotIdx;
        return true;
    }

    // Acquire a physical slot from the free list, or evict the LRU non-pinned tail under VRAM pressure.
    UInt32 slotIdx = rendercore::kInvalidPhysicalPageSlot;
    if (!m_freeSlots.isEmpty())
    {
        slotIdx = m_freeSlots[m_freeSlots.size() - 1u];
        m_freeSlots.popBack();
        ++m_usedPhysicalPages;
        // Back the slot before `writePage` or `GpuUploader` records its copy (grow-only: evictions reuse slots).
        static_cast<void>(rdg::commitReservedBufferImmediate(
            *m_pageBuffer,
            rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
            static_cast<UInt64>(slotIdx + 1u) * m_pageSlotBytes,
            m_committedPageBytes
        ));
    }
    else
    {
        if (m_lruTail == rendercore::kInvalidPhysicalPageSlot)
        {
            // Every physical slot is pinned (root pages exhausted VRAM budget).
            return false;
        }
        if (m_slots[m_lruTail].lastUsedFrame >= frameIndex)
        {
            // Even the least recently used page was used this frame: it is on the cut being drawn. Refuse rather than
            // evict it; the caller keeps the new page waiting until something falls off the cut.
            return false;
        }
        slotIdx = m_lruTail;
        lruRemove(slotIdx);

        PhysicalSlot& victim = m_slots[slotIdx];
        const UInt32 victimVpId = victim.virtualPageId;
        if (outEvicted != nullptr)
        {
            outEvicted->virtualPageId = victimVpId;
            outEvicted->physicalSlot = slotIdx;
            outEvicted->key = victim.key;
        }
        if (victimVpId < m_maxVirtualPages)
        {
            m_residencyCpu[victimVpId] = rendercore::PageResidencyEntry{};
            markResidencyDirty(victimVpId);
        }
        ++m_evictionCount;
    }

    PhysicalSlot& slot = m_slots[slotIdx];
    slot.virtualPageId = virtualPageId;
    slot.key = key;
    slot.lastUsedFrame = frameIndex;
    slot.lruPrev = rendercore::kInvalidPhysicalPageSlot;
    slot.lruNext = rendercore::kInvalidPhysicalPageSlot;
    slot.residentDependentCount = 0u;
    slot.inUse = true;
    slot.pinned = pinned;

    if (pinned)
    {
        ++m_pinnedPhysicalPages;
    }
    else
    {
        lruPushFront(slotIdx);
    }

    rendercore::PageResidencyEntry& entry = m_residencyCpu[virtualPageId];
    entry.physicalSlot = slotIdx;
    entry.byteOffset = slotIdx * m_pageSlotBytes;
    entry.byteSize = 0u;
    entry.flags = rendercore::PageResidencyFlags::Resident |
                  (pinned ? rendercore::PageResidencyFlags::Pinned : rendercore::PageResidencyFlags::None);
    markResidencyDirty(virtualPageId);

    outPhysicalSlot = slotIdx;
    return true;
}

void GeometryPagePool::touchPage(const UInt32 virtualPageId, const UInt64 frameIndex) noexcept
{
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    const rendercore::PageResidencyEntry& entry = m_residencyCpu[virtualPageId];
    if ((entry.flags & rendercore::PageResidencyFlags::Resident) == rendercore::PageResidencyFlags::None ||
        entry.physicalSlot >= m_maxPhysicalPages)
    {
        return;
    }
    m_slots[entry.physicalSlot].lastUsedFrame = frameIndex;
    lruRelink(entry.physicalSlot);
}

void GeometryPagePool::markPagePendingUpload(const UInt32 virtualPageId) noexcept
{
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    rendercore::PageResidencyEntry& entry = m_residencyCpu[virtualPageId];
    if (entry.physicalSlot >= m_maxPhysicalPages)
    {
        return;
    }
    // Exclude in-flight DMA upload slots from LRU eviction until `markPageUploadComplete` retires them.
    lruRemove(entry.physicalSlot);
    entry.flags =
        (entry.flags & ~rendercore::PageResidencyFlags::Resident) | rendercore::PageResidencyFlags::PendingUpload;
    markResidencyDirty(virtualPageId);
}

void GeometryPagePool::markPageUploadComplete(const UInt32 virtualPageId, const UInt32 byteSize) noexcept
{
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    rendercore::PageResidencyEntry& entry = m_residencyCpu[virtualPageId];
    if (entry.physicalSlot >= m_maxPhysicalPages)
    {
        return;
    }
    entry.byteSize = byteSize;
    entry.flags =
        (entry.flags & ~rendercore::PageResidencyFlags::PendingUpload) | rendercore::PageResidencyFlags::Resident;
    lruRelink(entry.physicalSlot);
    markResidencyDirty(virtualPageId);
}

void GeometryPagePool::addResidentDependent(const UInt32 virtualPageId) noexcept
{
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    const UInt32 slotIdx = m_residencyCpu[virtualPageId].physicalSlot;
    if (slotIdx >= m_maxPhysicalPages)
    {
        return;
    }
    ++m_slots[slotIdx].residentDependentCount;
    lruRelink(slotIdx);
}

void GeometryPagePool::removeResidentDependent(const UInt32 virtualPageId) noexcept
{
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    const UInt32 slotIdx = m_residencyCpu[virtualPageId].physicalSlot;
    if (slotIdx >= m_maxPhysicalPages || m_slots[slotIdx].residentDependentCount == 0u)
    {
        return;
    }
    --m_slots[slotIdx].residentDependentCount;
    lruRelink(slotIdx);
}

UInt32 GeometryPagePool::getResidentDependentCount(const UInt32 virtualPageId) const noexcept
{
    if (virtualPageId >= m_residencyCpu.size())
    {
        return 0u;
    }
    const UInt32 slotIdx = m_residencyCpu[virtualPageId].physicalSlot;
    return (slotIdx < m_maxPhysicalPages) ? m_slots[slotIdx].residentDependentCount : 0u;
}

void GeometryPagePool::freePage(const UInt32 virtualPageId) noexcept
{
    if (!isValid() || virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    rendercore::PageResidencyEntry& entry = m_residencyCpu[virtualPageId];
    if (((entry.flags & (rendercore::PageResidencyFlags::Resident | rendercore::PageResidencyFlags::PendingUpload)) ==
         rendercore::PageResidencyFlags::None) ||
        entry.physicalSlot >= m_maxPhysicalPages)
    {
        return;
    }

    const UInt32 slotIdx = entry.physicalSlot;
    PhysicalSlot& slot = m_slots[slotIdx];
    if (slot.pinned)
    {
        if (m_pinnedPhysicalPages > 0u)
        {
            --m_pinnedPhysicalPages;
        }
    }
    else
    {
        lruRemove(slotIdx);
    }

    slot = PhysicalSlot{};
    m_freeSlots.pushBack(slotIdx);
    if (m_usedPhysicalPages > 0u)
    {
        --m_usedPhysicalPages;
    }

    entry = rendercore::PageResidencyEntry{};
    markResidencyDirty(virtualPageId);
}

bool GeometryPagePool::writePageData(const UInt32 physicalSlot, const gp::ConstVectorView<UInt8> bytes) noexcept
{
    if (!isValid() || physicalSlot >= m_maxPhysicalPages || bytes.size() > m_pageSlotBytes)
    {
        return false;
    }
    const PhysicalSlot& slot = m_slots[physicalSlot];
    if (!slot.inUse)
    {
        return false;
    }
    if (bytes.size() == 0u)
    {
        return true;
    }

    const UInt32 byteOffset = physicalSlot * m_pageSlotBytes;
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped = cmdList.lockBuffer(
        m_pageBuffer.get(), byteOffset, static_cast<UInt32>(bytes.size()), rhi::resource::ResourceLockMode::WriteOnly
    );
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(mapped, bytes.data(), bytes.size());
    cmdList.unlockBuffer(m_pageBuffer.get());

    if (slot.virtualPageId < m_maxVirtualPages)
    {
        m_residencyCpu[slot.virtualPageId].byteSize = static_cast<UInt32>(bytes.size());
        markResidencyDirty(slot.virtualPageId);
    }
    return true;
}

bool GeometryPagePool::syncResidencyTableToGpu() noexcept
{
    if (!isValid())
    {
        return false;
    }
    if (!isResidencyDirty())
    {
        return true;
    }

    const UInt32 first = m_dirtyMinVirtualPage;
    const UInt32 count = (m_dirtyMaxVirtualPage - first) + 1u;
    const UInt32 byteOffset = first * static_cast<UInt32>(sizeof(rendercore::PageResidencyEntry));
    const UInt32 byteSize = count * static_cast<UInt32>(sizeof(rendercore::PageResidencyEntry));

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped =
        cmdList.lockBuffer(m_residencyBuffer.get(), byteOffset, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(mapped, m_residencyCpu.data() + first, byteSize);
    cmdList.unlockBuffer(m_residencyBuffer.get());

    m_dirtyMinVirtualPage = rendercore::kInvalidVirtualPageId;
    m_dirtyMaxVirtualPage = 0u;
    return true;
}

rhi::resource::Buffer* GeometryPagePool::getPageBuffer() const noexcept
{
    return m_pageBuffer.get();
}

UInt64 GeometryPagePool::getPageBufferDeviceAddress() const noexcept
{
    return m_pageBuffer.isValid() ? m_pageBuffer->getDeviceAddress() : 0u;
}

rhi::resource::Buffer* GeometryPagePool::getResidencyBuffer() const noexcept
{
    return m_residencyBuffer.get();
}

UInt64 GeometryPagePool::getResidencyBufferDeviceAddress() const noexcept
{
    return m_residencyBuffer.isValid() ? m_residencyBuffer->getDeviceAddress() : 0u;
}

rendercore::PageResidencyEntry GeometryPagePool::getResidencyEntry(const UInt32 virtualPageId) const noexcept
{
    return (virtualPageId < m_residencyCpu.size()) ? m_residencyCpu[virtualPageId] : rendercore::PageResidencyEntry{};
}

bool GeometryPagePool::isPageResident(const UInt32 virtualPageId) const noexcept
{
    if (virtualPageId >= m_residencyCpu.size())
    {
        return false;
    }
    const rendercore::PageResidencyEntry& entry = m_residencyCpu[virtualPageId];
    return ((entry.flags & rendercore::PageResidencyFlags::Resident) != rendercore::PageResidencyFlags::None) &&
           (entry.physicalSlot < m_maxPhysicalPages);
}

bool GeometryPagePool::isResidencyDirty() const noexcept
{
    return m_dirtyMinVirtualPage != rendercore::kInvalidVirtualPageId;
}

PagePoolStats GeometryPagePool::getStats() const noexcept
{
    PagePoolStats stats{};
    stats.pageSlotBytes = m_pageSlotBytes;
    stats.maxPhysicalPages = m_maxPhysicalPages;
    stats.usedPhysicalPages = m_usedPhysicalPages;
    stats.pinnedPhysicalPages = m_pinnedPhysicalPages;
    stats.freePhysicalPages = m_maxPhysicalPages - m_usedPhysicalPages;
    stats.maxVirtualPages = m_maxVirtualPages;
    stats.registeredVirtualPages = m_registeredVirtualPages;
    stats.evictionCount = m_evictionCount;
    stats.totalVramBytes = static_cast<UInt64>(m_maxPhysicalPages) * m_pageSlotBytes;
    stats.usedVramBytes = static_cast<UInt64>(m_usedPhysicalPages) * m_pageSlotBytes;
    stats.committedVramBytes = m_committedPageBytes;
    return stats;
}

void GeometryPagePool::lruRelink(const UInt32 slotIdx) noexcept
{
    lruRemove(slotIdx);
    const PhysicalSlot& slot = m_slots[slotIdx];
    if (!slot.inUse || slot.pinned || slot.residentDependentCount > 0u || slot.virtualPageId >= m_maxVirtualPages)
    {
        return;
    }
    if ((m_residencyCpu[slot.virtualPageId].flags & rendercore::PageResidencyFlags::PendingUpload) !=
        rendercore::PageResidencyFlags::None)
    {
        return;
    }
    lruPushFront(slotIdx);
}

void GeometryPagePool::lruPushFront(const UInt32 slotIdx) noexcept
{
    PhysicalSlot& node = m_slots[slotIdx];
    node.lruPrev = rendercore::kInvalidPhysicalPageSlot;
    node.lruNext = m_lruHead;
    if (m_lruHead != rendercore::kInvalidPhysicalPageSlot)
    {
        m_slots[m_lruHead].lruPrev = slotIdx;
    }
    else
    {
        m_lruTail = slotIdx;
    }
    m_lruHead = slotIdx;
}

void GeometryPagePool::lruRemove(const UInt32 slotIdx) noexcept
{
    PhysicalSlot& node = m_slots[slotIdx];
    const UInt32 prev = node.lruPrev;
    const UInt32 next = node.lruNext;

    if (prev != rendercore::kInvalidPhysicalPageSlot)
    {
        m_slots[prev].lruNext = next;
    }
    else if (m_lruHead == slotIdx)
    {
        m_lruHead = next;
    }

    if (next != rendercore::kInvalidPhysicalPageSlot)
    {
        m_slots[next].lruPrev = prev;
    }
    else if (m_lruTail == slotIdx)
    {
        m_lruTail = prev;
    }

    node.lruPrev = rendercore::kInvalidPhysicalPageSlot;
    node.lruNext = rendercore::kInvalidPhysicalPageSlot;
}

void GeometryPagePool::markResidencyDirty(const UInt32 virtualPageId) noexcept
{
    if (m_dirtyMinVirtualPage == rendercore::kInvalidVirtualPageId)
    {
        m_dirtyMinVirtualPage = virtualPageId;
        m_dirtyMaxVirtualPage = virtualPageId;
    }
    else
    {
        if (virtualPageId < m_dirtyMinVirtualPage)
        {
            m_dirtyMinVirtualPage = virtualPageId;
        }
        if (virtualPageId > m_dirtyMaxVirtualPage)
        {
            m_dirtyMaxVirtualPage = virtualPageId;
        }
    }
}

}   // namespace gp::renderer
