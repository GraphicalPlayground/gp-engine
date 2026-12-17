// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuTlsfAllocator.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "maths/base/Bitwise.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Invalid offset returned for a dead handle.
constexpr UInt32 kInvalidOffset = 0xFFFFFFFFu;

/// @brief Node budget for `maxAllocations` live ranges: one node each, plus at most one free region between and after.
[[nodiscard]] UInt32 computeNodeBudget(const UInt32 maxAllocations) noexcept
{
    return maxAllocations * 2u + 1u;
}

}   // namespace

GpuTlsfAllocator::GpuTlsfAllocator(
    const UInt32 capacityInBytes, const UInt32 initialMaxAllocations, const UInt32 alignment
) noexcept
    : m_capacityInBytes(capacityInBytes)
    , m_alignment(alignment)
    , m_alignmentShift(math::floorLog2(alignment))
    , m_maxAllocations((initialMaxAllocations > 0u) ? initialMaxAllocations : 1u)
{
    GP_ASSERT(
        math::isPowerOfTwo(alignment) && alignment >= 4u, "GpuTlsfAllocator alignment must be a power of two >= 4."
    );
    m_allocator = gp::makeUnique<memory::OffsetAllocator>(
        m_capacityInBytes >> m_alignmentShift, computeNodeBudget(m_maxAllocations)
    );
}

GpuTlsfAllocator::~GpuTlsfAllocator() noexcept = default;

GpuTlsfHandle GpuTlsfAllocator::allocate(const UInt32 sizeInBytes) noexcept
{
    if (sizeInBytes == 0u || sizeInBytes > m_capacityInBytes)
    {
        return kInvalidGpuTlsfHandle;
    }
    if (m_liveCount == m_maxAllocations)
    {
        rebuild(m_capacityInBytes, m_maxAllocations * 2u);
    }

    const UInt32 units = (sizeInBytes + m_alignment - 1u) >> m_alignmentShift;
    const memory::OffsetAllocation allocation = m_allocator->allocate(units);
    if (!allocation.isValid())
    {
        return kInvalidGpuTlsfHandle;
    }

    GpuTlsfHandle handle = kInvalidGpuTlsfHandle;
    if (!m_freeHandles.isEmpty())
    {
        handle = m_freeHandles.back();
        m_freeHandles.popBack();
    }
    else
    {
        handle = static_cast<GpuTlsfHandle>(m_entries.size());
        m_entries.pushBack(Entry{});
    }
    m_entries[handle] = Entry{ allocation, units };
    m_allocatedBytes += units << m_alignmentShift;
    ++m_liveCount;
    return handle;
}

void GpuTlsfAllocator::grow(const UInt32 newCapacityInBytes) noexcept
{
    if (newCapacityInBytes > m_capacityInBytes)
    {
        rebuild(newCapacityInBytes, m_maxAllocations);
    }
}

void GpuTlsfAllocator::free(const GpuTlsfHandle handle) noexcept
{
    if (handle >= static_cast<UInt32>(m_entries.size()) || !m_entries[handle].allocation.isValid())
    {
        return;
    }
    Entry& entry = m_entries[handle];
    m_allocator->free(entry.allocation);
    m_allocatedBytes -= entry.units << m_alignmentShift;
    --m_liveCount;
    entry = Entry{};
    m_freeHandles.pushBack(handle);
}

UInt32 GpuTlsfAllocator::compact(const UInt32 maxBytesToMove, gp::Vector<GpuTlsfMove>& outMoves) noexcept
{
    outMoves.clear();
    sortLiveByOffset();

    // Everything below `packedEnd` is live and gap-free, and nothing live lies in `[packedEnd, current offset)`:
    // freeing the current range coalesces it with that hole, so the region always holds its packed placement.
    UInt32 packedEnd = 0u;
    UInt32 movedBytes = 0u;
    for (const GpuTlsfHandle handle: m_order)
    {
        Entry& entry = m_entries[handle];
        if (entry.allocation.offset != packedEnd)
        {
            const UInt32 bytes = entry.units << m_alignmentShift;
            if (bytes > maxBytesToMove - movedBytes)
            {
                break;
            }
            const UInt32 srcOffset = entry.allocation.offset;
            m_allocator->free(entry.allocation);
            entry.allocation = m_allocator->allocateAt(packedEnd, entry.units);
            GP_ASSERT(entry.allocation.isValid(), "GpuTlsfAllocator::compact failed to re-place a range.");
            outMoves.pushBack(GpuTlsfMove{ srcOffset << m_alignmentShift, packedEnd << m_alignmentShift, bytes });
            movedBytes += bytes;
        }
        packedEnd += entry.units;
    }
    return movedBytes;
}

UInt32 GpuTlsfAllocator::getOffset(const GpuTlsfHandle handle) const noexcept
{
    if (handle >= static_cast<UInt32>(m_entries.size()) || !m_entries[handle].allocation.isValid())
    {
        return kInvalidOffset;
    }
    return m_entries[handle].allocation.offset << m_alignmentShift;
}

UInt32 GpuTlsfAllocator::getSize(const GpuTlsfHandle handle) const noexcept
{
    if (handle >= static_cast<UInt32>(m_entries.size()) || !m_entries[handle].allocation.isValid())
    {
        return 0u;
    }
    return m_entries[handle].units << m_alignmentShift;
}

UInt32 GpuTlsfAllocator::getUsedExtent() const noexcept
{
    UInt32 extentUnits = 0u;
    for (const Entry& entry: m_entries)
    {
        if (entry.allocation.isValid() && entry.allocation.offset + entry.units > extentUnits)
        {
            extentUnits = entry.allocation.offset + entry.units;
        }
    }
    return extentUnits << m_alignmentShift;
}

Float32 GpuTlsfAllocator::getFragmentation() const noexcept
{
    const UInt32 extent = getUsedExtent();
    if (extent == 0u)
    {
        return 0.0f;
    }
    return 1.0f - static_cast<Float32>(m_allocatedBytes) / static_cast<Float32>(extent);
}

void GpuTlsfAllocator::rebuild(const UInt32 capacityInBytes, const UInt32 maxAllocations) noexcept
{
    sortLiveByOffset();
    gp::UniquePtr<memory::OffsetAllocator> allocator =
        gp::makeUnique<memory::OffsetAllocator>(capacityInBytes >> m_alignmentShift, computeNodeBudget(maxAllocations));
    // Ascending placement only ever splits the single tail region, so `live + gaps + 1` nodes always suffice.
    for (const GpuTlsfHandle handle: m_order)
    {
        Entry& entry = m_entries[handle];
        entry.allocation = allocator->allocateAt(entry.allocation.offset, entry.units);
        GP_ASSERT(entry.allocation.isValid(), "GpuTlsfAllocator::rebuild failed to re-place a range.");
    }
    m_allocator = std::move(allocator);
    m_capacityInBytes = capacityInBytes;
    m_maxAllocations = maxAllocations;
}

void GpuTlsfAllocator::sortLiveByOffset() noexcept
{
    m_order.clear();
    for (UInt32 handle = 0u; handle < static_cast<UInt32>(m_entries.size()); ++handle)
    {
        if (m_entries[handle].allocation.isValid())
        {
            m_order.pushBack(handle);
        }
    }
    const gp::Vector<Entry>& entries = m_entries;
    m_order.sort(
        [&entries](const GpuTlsfHandle lhs, const GpuTlsfHandle rhs) -> bool
    {
        return entries[lhs].allocation.offset < entries[rhs].allocation.offset;
    }
    );
}

}   // namespace gp::renderer
