// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shadows/vsm/VsmPagePool.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "sync/SyncEnums.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::renderer
{

VsmProjectionData buildDirectionalClipmapProjection(
    const math::Vector3<Float32>& sunDirection,
    const math::Vector3<Float32>& cameraPosition,
    const UInt32 level,
    const Float32 baseHalfExtent,
    const UInt32 vsmId
) noexcept
{
    // A zero sun direction falls back to straight down from `+Y`.
    const Float32 sunLength = sunDirection.length();
    const math::Vector3F lightDir = (sunLength > 1e-6f) ? sunDirection / sunLength : math::Vector3F{ 0.0f, 1.0f, 0.0f };
    const math::Vector3F worldUp =
        (gp::math::abs(lightDir.y) > 0.98f) ? math::Vector3F{ 0.0f, 0.0f, 1.0f } : math::Vector3F{ 0.0f, 1.0f, 0.0f };
    // Rows 0..2 of the light rotation are its right, up and forward (`lightDir`) axes.
    const math::Matrix4x4F lightRotation = math::Matrix4x4F::lookAtLH(math::Vector3F{ 0.0f }, lightDir, worldUp);

    const UInt32 clampedLevel = (level < kVsmMaxClipmapLevels) ? level : (kVsmMaxClipmapLevels - 1u);
    const Float32 halfExtent =
        ((baseHalfExtent > 0.5f) ? baseHalfExtent : 4.0f) * static_cast<Float32>(1u << clampedLevel);
    const Float32 pageWorldSize = (2.0f * halfExtent) / static_cast<Float32>(kVsmPageTableDim);

    // Snap the clipmap center in light space to whole pages so cached static pages stay valid across sub-page camera
    // motion: the light-space camera position, floored per axis, mapped back to world space.
    const math::Vector3F lightSpaceCamera = lightRotation.transformDirection(cameraPosition);
    const math::Vector3F snappedLightSpace{
        gp::math::floor(lightSpaceCamera.x / pageWorldSize) * pageWorldSize,
        gp::math::floor(lightSpaceCamera.y / pageWorldSize) * pageWorldSize,
        gp::math::floor(lightSpaceCamera.z / pageWorldSize) * pageWorldSize,
    };
    const math::Vector3F snappedCenter = lightRotation.transposed().transformDirection(snappedLightSpace);

    // Reverse-Z slab of +/- `4 * halfExtent` around the center: the near plane sits toward the sun (`-lightDir`), so
    // `nearZ = +depthRange` and `farZ = -depthRange` in the light view (closer to the sun -> higher depth).
    const Float32 depthRange = halfExtent * 4.0f;
    const math::Matrix4x4F lightView = math::Matrix4x4F::lookAtLH(snappedCenter, snappedCenter + lightDir, worldUp);
    const math::Matrix4x4F lightProjection =
        math::Matrix4x4F::orthographicReverseZLH(2.0f * halfExtent, 2.0f * halfExtent, depthRange, -depthRange);

    VsmProjectionData proj{};
    rendercore::toGpuColumnMajor(lightProjection * lightView, proj.viewProj);

    proj.worldCenterExtent[0] = snappedCenter.x;
    proj.worldCenterExtent[1] = snappedCenter.y;
    proj.worldCenterExtent[2] = snappedCenter.z;
    proj.worldCenterExtent[3] = halfExtent;
    proj.pageTableOffset = vsmId * kVsmPagesPerMap;
    proj.clipmapLevel = clampedLevel;
    proj.lightType = VsmLightType::DirectionalClipmap;
    proj.lightId = 0u;
    return proj;
}

VsmPhysicalPagePool::VsmPhysicalPagePool(const VsmPoolDesc& desc) noexcept
{
    UInt32 atlasPagesX = 0u;
    UInt32 atlasPagesY = 0u;
    if (desc.maxVirtualMaps == 0u || !computeVsmAtlasLayout(desc.maxPhysicalPages, atlasPagesX, atlasPagesY))
    {
        return;
    }

    m_maxVirtualMaps = desc.maxVirtualMaps;
    m_maxPhysicalPages = desc.maxPhysicalPages;
    m_atlasPagesX = atlasPagesX;
    m_atlasPagesY = atlasPagesY;
    m_atlasWidth = m_atlasPagesX * kVsmPageSize;
    m_atlasHeight = m_atlasPagesY * kVsmPageSize;
    m_arraySliceCount = desc.enableStaticCache ? kVsmPhysicalSliceCountWithStatic : 1u;

    m_projections.resize(m_maxVirtualMaps);
    m_mapActive.resize(m_maxVirtualMaps, false);
    m_pageTableCpu.resize(
        static_cast<USize>(m_maxVirtualMaps) * kVsmPagesPerMap,
        packVsmPageEntry(kVsmUnmappedPhysicalPage, VsmPageFlags::None)
    );
    m_physicalSlots.resize(m_maxPhysicalPages);
    m_freeSlots.reserve(m_maxPhysicalPages);
    for (UInt32 i = m_maxPhysicalPages; i > 0u; --i)
    {
        m_freeSlots.pushBack(i - 1u);
    }

    if (desc.allocateGpuBuffers)
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const UInt32 pageTableBytes = m_maxVirtualMaps * kVsmPagesPerMap * static_cast<UInt32>(sizeof(UInt32));

        const rhi::resource::BufferUsageFlags rwFlags = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                        rhi::resource::BufferUsageFlags::UnorderedAccess |
                                                        rhi::resource::BufferUsageFlags::ShaderResource;

        m_pageTableBuffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createStructured("VSM.PageTable", pageTableBytes, sizeof(UInt32))
                .addUsage(rwFlags)
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );

        const rhi::resource::TextureCreateFlags poolTexFlags =
            rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;
        m_physicalPagePool = cmdList.createTexture(
            rhi::resource::TextureCreateDesc::create2DArray(
                "VSM.PhysicalPagePool",
                static_cast<Int32>(m_atlasWidth),
                static_cast<Int32>(m_atlasHeight),
                static_cast<UInt16>(m_arraySliceCount),
                rhi::PixelFormat::R32_UInt
            )
                .setFlags(poolTexFlags)
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
    }
}

VsmPhysicalPagePool::~VsmPhysicalPagePool() noexcept = default;

bool VsmPhysicalPagePool::isValid() const noexcept
{
    return m_maxVirtualMaps > 0u && m_maxPhysicalPages > 0u && m_atlasPagesX > 0u && m_atlasPagesY > 0u &&
           m_arraySliceCount > 0u;
}

bool VsmPhysicalPagePool::setVirtualMapProjection(const UInt32 vsmId, const VsmProjectionData& projection) noexcept
{
    if (vsmId >= m_maxVirtualMaps)
    {
        return false;
    }
    const bool changed =
        !m_mapActive[vsmId] ||
        (gp::memory::compareMemory(m_projections[vsmId].viewProj, projection.viewProj, sizeof(projection.viewProj)) !=
         0);
    m_projections[vsmId] = projection;
    m_projections[vsmId].pageTableOffset = vsmId * kVsmPagesPerMap;
    m_mapActive[vsmId] = true;
    if (changed)
    {
        invalidateVirtualMap(vsmId);
    }
    return true;
}

bool VsmPhysicalPagePool::scrollVirtualMapPages(
    const UInt32 vsmId, const VsmProjectionData& projection, const Int32 deltaPageX, const Int32 deltaPageY
) noexcept
{
    if (vsmId >= m_maxVirtualMaps)
    {
        return false;
    }

    const UInt32 base = vsmId * kVsmPagesPerMap;
    m_projections[vsmId] = projection;
    m_projections[vsmId].pageTableOffset = base;
    m_mapActive[vsmId] = true;

    if (deltaPageX == 0 && deltaPageY == 0)
    {
        return true;
    }

    const Int32 dim = static_cast<Int32>(kVsmPageTableDim);
    const UInt32 unmappedEntry = packVsmPageEntry(kVsmUnmappedPhysicalPage, VsmPageFlags::None);
    m_scrollScratch.resize(kVsmPagesPerMap);
    for (UInt32 i = 0u; i < kVsmPagesPerMap; ++i)
    {
        m_scrollScratch[i] = unmappedEntry;
    }

    for (Int32 oldY = 0; oldY < dim; ++oldY)
    {
        for (Int32 oldX = 0; oldX < dim; ++oldX)
        {
            const UInt32 oldLocal = static_cast<UInt32>(oldY) * kVsmPageTableDim + static_cast<UInt32>(oldX);
            const UInt32 entry = m_pageTableCpu[base + oldLocal];
            if ((entry & static_cast<UInt32>(VsmPageFlags::Allocated)) == 0u)
            {
                continue;
            }

            const UInt32 physIdx = unpackVsmPhysicalPage(entry);
            const Int32 newX = oldX - deltaPageX;
            const Int32 newY = oldY + deltaPageY;
            if (newX >= 0 && newX < dim && newY >= 0 && newY < dim)
            {
                const UInt32 newLocal = static_cast<UInt32>(newY) * kVsmPageTableDim + static_cast<UInt32>(newX);
                m_scrollScratch[newLocal] = entry;
                if (physIdx < m_maxPhysicalPages)
                {
                    m_physicalSlots[physIdx].flatVirtualIndex = base + newLocal;
                }
            }
            else if (physIdx < m_maxPhysicalPages && m_physicalSlots[physIdx].inUse)
            {
                lruRemove(physIdx);
                m_physicalSlots[physIdx].inUse = false;
                m_physicalSlots[physIdx].flatVirtualIndex = 0xFFFFFFFFu;
                m_freeSlots.pushBack(physIdx);
                if (m_allocatedPhysicalPages > 0u)
                {
                    --m_allocatedPhysicalPages;
                }
            }
        }
    }

    gp::memory::copyMemory(m_pageTableCpu.data() + base, m_scrollScratch.data(), kVsmPagesPerMap * sizeof(UInt32));
    return true;
}

void VsmPhysicalPagePool::beginFrame(const UInt64 frameIndex) noexcept
{
    m_frameIndex = frameIndex;
    m_dirtyPages.clear();
    m_cachedHitsThisFrame = 0u;
    m_evictionsThisFrame = 0u;

    const UInt32 clearMask = ~static_cast<UInt32>(VsmPageFlags::Requested);
    for (USize i = 0u; i < m_pageTableCpu.size(); ++i)
    {
        m_pageTableCpu[i] &= clearMask;
    }
}

void VsmPhysicalPagePool::processRequestedPages(const gp::ConstVectorView<VsmPageCoord> requestedPages) noexcept
{
    for (USize i = 0u; i < requestedPages.size(); ++i)
    {
        const VsmPageCoord& coord = requestedPages[i];
        if (coord.vsmId >= m_maxVirtualMaps || coord.pageX >= kVsmPageTableDim || coord.pageY >= kVsmPageTableDim)
        {
            continue;
        }
        const UInt32 flatIdx = coord.vsmId * kVsmPagesPerMap + coord.pageY * kVsmPageTableDim + coord.pageX;
        UInt32 entry = m_pageTableCpu[flatIdx];

        // Deduplicate within the same frame.
        if ((entry & static_cast<UInt32>(VsmPageFlags::Requested)) != 0u)
        {
            continue;
        }
        entry |= static_cast<UInt32>(VsmPageFlags::Requested);

        // Case 1: Clean cached page -> touch LRU and skip rasterization (0 redraws).
        if (isVsmPageCleanCached(entry))
        {
            const UInt32 physIdx = unpackVsmPhysicalPage(entry);
            m_physicalSlots[physIdx].lastUsedFrame = m_frameIndex;
            lruRemove(physIdx);
            lruPushFront(physIdx);
            m_pageTableCpu[flatIdx] = entry;
            ++m_cachedHitsThisFrame;
            ++m_totalCachedRedrawsSkipped;
            continue;
        }

        // Case 2: Already mapped & dirty -> touch LRU and schedule dirty rasterization.
        if ((entry & static_cast<UInt32>(VsmPageFlags::Allocated)) != 0u)
        {
            const UInt32 physIdx = unpackVsmPhysicalPage(entry);
            m_physicalSlots[physIdx].lastUsedFrame = m_frameIndex;
            lruRemove(physIdx);
            lruPushFront(physIdx);
            m_pageTableCpu[flatIdx] = entry;
            m_dirtyPages.pushBack(VsmDirtyPageRecord{ coord.vsmId, physIdx, coord.pageX, coord.pageY });
            continue;
        }

        // Case 3: Unmapped -> allocate from free list or evict LRU tail.
        UInt32 physIdx = kVsmUnmappedPhysicalPage;
        if (!m_freeSlots.isEmpty())
        {
            physIdx = m_freeSlots[m_freeSlots.size() - 1u];
            m_freeSlots.popBack();
            ++m_allocatedPhysicalPages;
        }
        else if (m_lruTail != 0xFFFFFFFFu)
        {
            physIdx = m_lruTail;
            lruRemove(physIdx);
            const UInt32 oldFlat = m_physicalSlots[physIdx].flatVirtualIndex;
            if (oldFlat < m_pageTableCpu.size())
            {
                m_pageTableCpu[oldFlat] = packVsmPageEntry(kVsmUnmappedPhysicalPage, VsmPageFlags::None);
            }
            ++m_evictionsThisFrame;
        }
        else
        {
            continue;
        }

        PhysicalPageSlot& slot = m_physicalSlots[physIdx];
        slot.flatVirtualIndex = flatIdx;
        slot.lastUsedFrame = m_frameIndex;
        slot.inUse = true;
        lruPushFront(physIdx);

        m_pageTableCpu[flatIdx] =
            packVsmPageEntry(physIdx, VsmPageFlags::Requested | VsmPageFlags::Allocated | VsmPageFlags::DirtyStatic);
        m_dirtyPages.pushBack(VsmDirtyPageRecord{ coord.vsmId, physIdx, coord.pageX, coord.pageY });
    }
}

void VsmPhysicalPagePool::invalidateStaticBounds(
    const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax
) noexcept
{
    invalidateBoundsInternal(worldMin, worldMax, VsmPageFlags::DirtyStatic);
}

void VsmPhysicalPagePool::invalidateDynamicBounds(
    const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax
) noexcept
{
    invalidateBoundsInternal(worldMin, worldMax, VsmPageFlags::DirtyDynamic);
}

void VsmPhysicalPagePool::invalidateVirtualMap(const UInt32 vsmId) noexcept
{
    if (vsmId >= m_maxVirtualMaps)
    {
        return;
    }
    const UInt32 base = vsmId * kVsmPagesPerMap;
    for (UInt32 i = 0u; i < kVsmPagesPerMap; ++i)
    {
        UInt32& entry = m_pageTableCpu[base + i];
        if ((entry & static_cast<UInt32>(VsmPageFlags::Allocated)) != 0u)
        {
            entry =
                (entry & ~static_cast<UInt32>(VsmPageFlags::Cached)) | static_cast<UInt32>(VsmPageFlags::DirtyStatic);
        }
    }
}

void VsmPhysicalPagePool::commitDirtyPagesRendered() noexcept
{
    const UInt32 clearDirty =
        ~(static_cast<UInt32>(VsmPageFlags::DirtyStatic) | static_cast<UInt32>(VsmPageFlags::DirtyDynamic));
    for (USize i = 0u; i < m_dirtyPages.size(); ++i)
    {
        const VsmDirtyPageRecord& rec = m_dirtyPages[i];
        const UInt32 flatIdx = rec.vsmId * kVsmPagesPerMap + rec.pageY * kVsmPageTableDim + rec.pageX;
        if (flatIdx < m_pageTableCpu.size())
        {
            m_pageTableCpu[flatIdx] =
                (m_pageTableCpu[flatIdx] & clearDirty) | static_cast<UInt32>(VsmPageFlags::Cached);
        }
    }
}

gp::ConstVectorView<VsmDirtyPageRecord> VsmPhysicalPagePool::getDirtyPages() const noexcept
{
    return gp::ConstVectorView<VsmDirtyPageRecord>(m_dirtyPages.data(), m_dirtyPages.size());
}

UInt32 VsmPhysicalPagePool::getPageTableEntry(const UInt32 vsmId, const UInt32 pageX, const UInt32 pageY) const noexcept
{
    if (vsmId >= m_maxVirtualMaps || pageX >= kVsmPageTableDim || pageY >= kVsmPageTableDim)
    {
        return packVsmPageEntry(kVsmUnmappedPhysicalPage, VsmPageFlags::None);
    }
    return m_pageTableCpu[vsmId * kVsmPagesPerMap + pageY * kVsmPageTableDim + pageX];
}

bool VsmPhysicalPagePool::getPhysicalPageCoord(
    const UInt32 physicalPageIndex, UInt32& outPageX, UInt32& outPageY
) const noexcept
{
    if (physicalPageIndex >= m_maxPhysicalPages || m_atlasPagesX == 0u)
    {
        outPageX = 0u;
        outPageY = 0u;
        return false;
    }
    outPageX = physicalPageIndex % m_atlasPagesX;
    outPageY = physicalPageIndex / m_atlasPagesX;
    return true;
}

bool VsmPhysicalPagePool::getPhysicalPageTexelOrigin(
    const UInt32 physicalPageIndex, UInt32& outTexelX, UInt32& outTexelY
) const noexcept
{
    UInt32 pageX = 0u;
    UInt32 pageY = 0u;
    if (!getPhysicalPageCoord(physicalPageIndex, pageX, pageY))
    {
        outTexelX = 0u;
        outTexelY = 0u;
        return false;
    }
    outTexelX = pageX * kVsmPageSize;
    outTexelY = pageY * kVsmPageSize;
    return true;
}

rhi::resource::Buffer* VsmPhysicalPagePool::getPageTableBuffer() const noexcept
{
    return m_pageTableBuffer.get();
}

rhi::resource::Texture* VsmPhysicalPagePool::getPhysicalPagePoolTexture() const noexcept
{
    return m_physicalPagePool.get();
}

bool VsmPhysicalPagePool::syncPageTableToGpu() noexcept
{
    if (!m_pageTableBuffer.isValid())
    {
        return false;
    }
    const UInt32 byteSize = static_cast<UInt32>(m_pageTableCpu.size() * sizeof(UInt32));
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped =
        cmdList.lockBuffer(m_pageTableBuffer.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(mapped, m_pageTableCpu.data(), byteSize);
    cmdList.unlockBuffer(m_pageTableBuffer.get());
    return true;
}

VsmFrameData VsmPhysicalPagePool::importIntoGraph(gp::rdg::RDGBuilder& builder) const noexcept
{
    using gp::rhi::sync::ResourceAccess;
    VsmFrameData frameData{};
    frameData.atlasPagesX = m_atlasPagesX;
    frameData.arraySliceCount = m_arraySliceCount;
    for (UInt32 i = 0u; i < m_maxVirtualMaps; ++i)
    {
        if (m_mapActive[i])
        {
            ++frameData.activeVirtualMapCount;
        }
    }
    if (m_pageTableBuffer.isValid())
    {
        frameData.pageTable = builder.importExternalBuffer(
            "VSM.PageTable", m_pageTableBuffer.get(), ResourceAccess::UAVCompute, ResourceAccess::UAVCompute
        );
    }
    if (m_physicalPagePool.isValid())
    {
        frameData.physicalPagePool = builder.importExternalTexture(
            "VSM.PhysicalPagePool", m_physicalPagePool.get(), ResourceAccess::UAVCompute, ResourceAccess::UAVCompute
        );
    }
    frameData.isEnabled = frameData.pageTable.isValid() && frameData.physicalPagePool.isValid();
    return frameData;
}

void VsmPhysicalPagePool::releaseGpuResources() noexcept
{
    m_pageTableBuffer.reset();
    m_physicalPagePool.reset();
}

VsmPoolStats VsmPhysicalPagePool::getStats() const noexcept
{
    VsmPoolStats stats{};
    for (UInt32 i = 0u; i < m_maxVirtualMaps; ++i)
    {
        if (m_mapActive[i])
        {
            ++stats.virtualMapCount;
        }
    }
    stats.maxVirtualMaps = m_maxVirtualMaps;
    stats.maxPhysicalPages = m_maxPhysicalPages;
    stats.allocatedPhysicalPages = m_allocatedPhysicalPages;
    stats.freePhysicalPages = static_cast<UInt32>(m_freeSlots.size());
    stats.atlasPagesX = m_atlasPagesX;
    stats.atlasPagesY = m_atlasPagesY;
    stats.atlasWidth = m_atlasWidth;
    stats.atlasHeight = m_atlasHeight;
    stats.arraySliceCount = m_arraySliceCount;
    stats.cachedHitsThisFrame = m_cachedHitsThisFrame;
    stats.dirtyPagesThisFrame = static_cast<UInt32>(m_dirtyPages.size());
    stats.evictionsThisFrame = m_evictionsThisFrame;
    stats.totalCachedRedrawsSkipped = m_totalCachedRedrawsSkipped;

    const UInt64 pageTableBytes =
        static_cast<UInt64>(m_maxVirtualMaps) * static_cast<UInt64>(kVsmPagesPerMap) * sizeof(UInt32);
    const UInt64 poolTextureBytes = static_cast<UInt64>(m_atlasWidth) * static_cast<UInt64>(m_atlasHeight) *
                                    static_cast<UInt64>(m_arraySliceCount) * sizeof(UInt32);
    stats.vramBytes =
        (m_pageTableBuffer.isValid() ? pageTableBytes : 0u) + (m_physicalPagePool.isValid() ? poolTextureBytes : 0u);
    return stats;
}

void VsmPhysicalPagePool::lruPushFront(const UInt32 slotIdx) noexcept
{
    PhysicalPageSlot& node = m_physicalSlots[slotIdx];
    node.lruPrev = 0xFFFFFFFFu;
    node.lruNext = m_lruHead;
    if (m_lruHead != 0xFFFFFFFFu)
    {
        m_physicalSlots[m_lruHead].lruPrev = slotIdx;
    }
    else
    {
        m_lruTail = slotIdx;
    }
    m_lruHead = slotIdx;
}

void VsmPhysicalPagePool::lruRemove(const UInt32 slotIdx) noexcept
{
    PhysicalPageSlot& node = m_physicalSlots[slotIdx];
    const UInt32 prev = node.lruPrev;
    const UInt32 next = node.lruNext;
    if (prev != 0xFFFFFFFFu)
    {
        m_physicalSlots[prev].lruNext = next;
    }
    else if (m_lruHead == slotIdx)
    {
        m_lruHead = next;
    }
    if (next != 0xFFFFFFFFu)
    {
        m_physicalSlots[next].lruPrev = prev;
    }
    else if (m_lruTail == slotIdx)
    {
        m_lruTail = prev;
    }
    node.lruPrev = 0xFFFFFFFFu;
    node.lruNext = 0xFFFFFFFFu;
}

void VsmPhysicalPagePool::invalidateBoundsInternal(
    const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax, const VsmPageFlags dirtyFlag
) noexcept
{
    const math::Vector3<Float32> corners[8]{
        { worldMin.x, worldMin.y, worldMin.z },
        { worldMax.x, worldMin.y, worldMin.z },
        { worldMin.x, worldMax.y, worldMin.z },
        { worldMax.x, worldMax.y, worldMin.z },
        { worldMin.x, worldMin.y, worldMax.z },
        { worldMax.x, worldMin.y, worldMax.z },
        { worldMin.x, worldMax.y, worldMax.z },
        { worldMax.x, worldMax.y, worldMax.z },
    };

    for (UInt32 vsmId = 0u; vsmId < m_maxVirtualMaps; ++vsmId)
    {
        if (!m_mapActive[vsmId])
        {
            continue;
        }
        const Float32(&vp)[16] = m_projections[vsmId].viewProj;
        Float32 minU = 2.0f;
        Float32 maxU = -1.0f;
        Float32 minV = 2.0f;
        Float32 maxV = -1.0f;
        for (const math::Vector3<Float32>& c: corners)
        {
            const Float32 cx = vp[0] * c.x + vp[4] * c.y + vp[8] * c.z + vp[12];
            const Float32 cy = vp[1] * c.x + vp[5] * c.y + vp[9] * c.z + vp[13];
            const Float32 cw = vp[3] * c.x + vp[7] * c.y + vp[11] * c.z + vp[15];
            const Float32 invW = (gp::math::abs(cw) > 1e-6f) ? (1.0f / cw) : 1.0f;
            const Float32 u = (cx * invW) * 0.5f + 0.5f;
            const Float32 v = 0.5f - (cy * invW) * 0.5f;
            minU = gp::math::min(minU, u);
            maxU = gp::math::max(maxU, u);
            minV = gp::math::min(minV, v);
            maxV = gp::math::max(maxV, v);
        }
        if (maxU < 0.0f || minU > 1.0f || maxV < 0.0f || minV > 1.0f)
        {
            continue;
        }
        const UInt32 px0 = static_cast<UInt32>(gp::math::clamp(gp::math::floor(minU * kVsmPageTableDim), 0.0f, 127.0f));
        const UInt32 px1 = static_cast<UInt32>(gp::math::clamp(gp::math::floor(maxU * kVsmPageTableDim), 0.0f, 127.0f));
        const UInt32 py0 = static_cast<UInt32>(gp::math::clamp(gp::math::floor(minV * kVsmPageTableDim), 0.0f, 127.0f));
        const UInt32 py1 = static_cast<UInt32>(gp::math::clamp(gp::math::floor(maxV * kVsmPageTableDim), 0.0f, 127.0f));
        const UInt32 base = vsmId * kVsmPagesPerMap;
        for (UInt32 py = py0; py <= py1; ++py)
        {
            for (UInt32 px = px0; px <= px1; ++px)
            {
                UInt32& entry = m_pageTableCpu[base + py * kVsmPageTableDim + px];
                if ((entry & static_cast<UInt32>(VsmPageFlags::Allocated)) != 0u)
                {
                    entry = (entry & ~static_cast<UInt32>(VsmPageFlags::Cached)) | static_cast<UInt32>(dirtyFlag);
                }
            }
        }
    }
}

}   // namespace gp::renderer
