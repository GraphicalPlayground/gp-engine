// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/RDGTransientAllocator.hpp"
#include "algorithms/Sort.hpp"
#include "compiler/RDGCompiler.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "validation/RDGDebugModes.hpp"
#include <new>   // IWYU pragma: keep

namespace gp::rdg
{

namespace
{

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGTransientAliasing(
    "r.RDG.TransientAliasing",
    1,
    "0: back every transient RDG texture with its own committed pooled texture; 1: pack transient textures whose " "lifetimes do not overlap onto shared heaps when the RHI supports placed resources.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

/// @brief Rounds `value` up to `alignment` (a power of two, or 0/1 for none).
[[nodiscard]] constexpr gp::UInt64 alignUp(const gp::UInt64 value, const gp::UInt64 alignment) noexcept
{
    return (alignment <= 1u) ? value : (value + alignment - 1u) & ~(alignment - 1u);
}

/// @brief Checks whether two inclusive pass ranges share a pass.
[[nodiscard]] constexpr bool
    areLifetimesOverlapping(const RDGTransientInterval& lhs, const RDGTransientInterval& rhs) noexcept
{
    return lhs.firstOrder <= rhs.lastOrder && rhs.firstOrder <= lhs.lastOrder;
}

/// @brief Checks whether two byte ranges `[offset, offset + size)` intersect.
[[nodiscard]] constexpr bool areBytesOverlapping(
    const gp::UInt64 lhsOffset, const gp::UInt64 lhsSize, const gp::UInt64 rhsOffset, const gp::UInt64 rhsSize
) noexcept
{
    return lhsOffset < rhsOffset + rhsSize && rhsOffset < lhsOffset + lhsSize;
}

}   // namespace

bool isTransientAliasingEnabled() noexcept
{
    return rhi::getRHIGlobals().supportsTransientResourceAliasing &&
           g_cvarRDGTransientAliasing.getValueOnAnyThread() != 0 && !isImmediateModeEnabled();
}

bool packTransientIntervals(
    const gp::ConstVectorView<RDGTransientInterval> intervals,
    const gp::UInt64 heapSize,
    gp::memory::IAllocator& scratch,
    RDGTransientPlacement* const outPlacements
) noexcept
{
    const gp::UInt32 count = static_cast<gp::UInt32>(intervals.size());
    gp::UInt32* visitOrder = nullptr;
    if (!allocateArray(scratch, count, visitOrder))
    {
        return false;
    }

    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        visitOrder[i] = i;
        outPlacements[i] = RDGTransientPlacement{};
    }

    // Largest first, ties in declaration order: big resources claim low offsets, small ones fill the gaps.
    gp::algorithm::sort(
        visitOrder,
        count,
        [&intervals](const gp::UInt32 lhs, const gp::UInt32 rhs) -> bool
    {
        const gp::UInt64 lhsSize = intervals[lhs].size;
        const gp::UInt64 rhsSize = intervals[rhs].size;
        return (lhsSize != rhsSize) ? (lhsSize > rhsSize) : (lhs < rhs);
    }
    );

    gp::UInt32 heapCount = 0u;
    for (gp::UInt32 visit = 0u; visit < count; ++visit)
    {
        const gp::UInt32 index = visitOrder[visit];
        const RDGTransientInterval& interval = intervals[index];
        if (interval.size == 0u || interval.size > heapSize)
        {
            continue;
        }

        // Heap `heapCount` is always empty, so the loop places the interval at the latest there.
        for (gp::UInt32 heap = 0u; heap <= heapCount && outPlacements[index].heapIndex == kInvalidTransientHeap; ++heap)
        {
            gp::UInt64 bestOffset = heapSize;
            // Candidate `visit` is offset 0; candidate `c < visit` is the aligned end of placed resource `c`.
            for (gp::UInt32 candidate = 0u; candidate <= visit; ++candidate)
            {
                gp::UInt64 offset = 0u;
                if (candidate < visit)
                {
                    const gp::UInt32 blocker = visitOrder[candidate];
                    const RDGTransientPlacement& placed = outPlacements[blocker];
                    if (placed.heapIndex != heap || !areLifetimesOverlapping(intervals[blocker], interval))
                    {
                        continue;
                    }
                    offset = alignUp(placed.offset + intervals[blocker].size, interval.alignment);
                }
                if (offset >= bestOffset || offset + interval.size > heapSize)
                {
                    continue;
                }

                bool isFree = true;
                for (gp::UInt32 other = 0u; other < visit && isFree; ++other)
                {
                    const gp::UInt32 otherIndex = visitOrder[other];
                    const RDGTransientPlacement& placed = outPlacements[otherIndex];
                    isFree = placed.heapIndex != heap || !areLifetimesOverlapping(intervals[otherIndex], interval) ||
                             !areBytesOverlapping(placed.offset, intervals[otherIndex].size, offset, interval.size);
                }
                if (isFree)
                {
                    bestOffset = offset;
                }
            }

            if (bestOffset < heapSize)
            {
                outPlacements[index] = RDGTransientPlacement{ .heapIndex = heap, .offset = bestOffset };
                heapCount = (heap == heapCount) ? heapCount + 1u : heapCount;
            }
        }
    }
    return true;
}

RDGTransientAllocator::RDGTransientAllocator(const gp::UInt32 evictFrameAge) noexcept
    : m_evictFrameAge(evictFrameAge)
{
    GP_CHECKF(
        isTransientEvictFrameAgeSafe(evictFrameAge),
        "RDG transient evict age %u is below kMaxFramesInFlight.",
        evictFrameAge
    );
}

RDGTransientAllocator::~RDGTransientAllocator() noexcept
{
    shutdown();
}

void RDGTransientAllocator::beginFrame(const gp::UInt64 frameIndex) noexcept
{
    m_currentFrame = frameIndex;
}

gp::UInt32 RDGTransientAllocator::endFrame() noexcept
{
    // An evicted texture's bytes are no longer named as an overlap by later acquires; `isTransientEvictFrameAgeSafe()`
    // guarantees no in-flight frame can still use them.
    gp::UInt32 evicted = 0u;
    for (gp::USize i = m_entries.size(); i-- > 0u;)
    {
        if (m_entries[i].lastUsedFrame + m_evictFrameAge < m_currentFrame)
        {
            m_entries.removeAtSwap(i, 1u);
            ++evicted;
        }
    }
    return evicted;
}

void RDGTransientAllocator::shutdown() noexcept
{
    // Resources first: they must be released before the heap memory they are bound to.
    m_entries.clear();
    m_rhiAllocator.reset();
}

void RDGTransientAllocator::setEvictFrameAge(const gp::UInt32 evictFrameAge) noexcept
{
    GP_CHECKF(
        isTransientEvictFrameAgeSafe(evictFrameAge),
        "RDG transient evict age %u is below kMaxFramesInFlight.",
        evictFrameAge
    );
    m_evictFrameAge = evictFrameAge;
}

bool RDGTransientAllocator::beginCompile() noexcept
{
    if (!isTransientAliasingEnabled() || rhi::getDynamicRHI() == nullptr)
    {
        return false;
    }
    if (!m_rhiAllocator.isValid())
    {
        m_rhiAllocator = rhi::getDynamicRHI()->createTransientResourceAllocator();
        if (!m_rhiAllocator.isValid())
        {
            return false;
        }
    }
    ++m_compileSerial;
    return true;
}

gp::UInt64 RDGTransientAllocator::getHeapSize() const noexcept
{
    return m_rhiAllocator.isValid() ? m_rhiAllocator->getHeapSize() : 0u;
}

bool RDGTransientAllocator::getRequirements(
    const rhi::resource::TextureDesc& desc, RDGTransientInterval& inOutInterval
) noexcept
{
    for (const Entry& entry: m_entries)
    {
        if (entry.texture.isValid() && entry.desc == desc)
        {
            inOutInterval.size = entry.size;
            inOutInterval.alignment = entry.alignment;
            return true;
        }
    }
    if (!m_rhiAllocator.isValid())
    {
        return false;
    }

    const rhi::resource::TextureCreateDesc createDesc(desc, rhi::sync::ResourceAccess::Unknown, "TransientProbe");
    const rhi::allocator::TransientAllocationRequirements requirements =
        m_rhiAllocator->getTextureRequirements(createDesc);
    inOutInterval.size = requirements.size;
    inOutInterval.alignment = requirements.alignment;
    return requirements.size != 0u;
}

gp::UInt32 RDGTransientAllocator::acquireTexture(
    const rhi::resource::TextureDesc& desc,
    const gp::StringView name,
    const RDGTransientPlacement& placement,
    const RDGTransientInterval& requirements
) noexcept
{
    Entry entry{};
    entry.desc = desc;
    const gp::UInt32 cached = claimCachedEntry(entry, false, placement);
    if (cached != kInvalidEntry)
    {
        return cached;
    }
    const rhi::resource::TextureCreateDesc createDesc(desc, rhi::sync::ResourceAccess::Unknown, name);
    entry.texture = m_rhiAllocator->createTexture(createDesc, placement.heapIndex, placement.offset);
    if (!entry.texture.isValid())
    {
        return kInvalidEntry;
    }
    return pushEntry(std::move(entry), placement, requirements);
}

gp::UInt32 RDGTransientAllocator::acquireBuffer(
    const rhi::resource::BufferDesc& desc,
    const gp::StringView name,
    const RDGTransientPlacement& placement,
    const RDGTransientInterval& requirements
) noexcept
{
    Entry entry{};
    entry.bufferDesc = desc;
    const gp::UInt32 cached = claimCachedEntry(entry, true, placement);
    if (cached != kInvalidEntry)
    {
        return cached;
    }
    const rhi::resource::BufferCreateDesc createDesc(name, desc);
    entry.buffer = m_rhiAllocator->createBuffer(createDesc, placement.heapIndex, placement.offset);
    if (!entry.buffer.isValid())
    {
        return kInvalidEntry;
    }
    return pushEntry(std::move(entry), placement, requirements);
}

gp::UInt32 RDGTransientAllocator::claimCachedEntry(
    const Entry& key, const bool isBuffer, const RDGTransientPlacement& placement
) noexcept
{
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(m_entries.size()); ++i)
    {
        Entry& entry = m_entries[i];
        const bool isSameKey = isBuffer ? (entry.buffer.isValid() && entry.bufferDesc == key.bufferDesc)
                                        : (entry.texture.isValid() && entry.desc == key.desc);
        if (entry.compileSerial != m_compileSerial && entry.placement.heapIndex == placement.heapIndex &&
            entry.placement.offset == placement.offset && isSameKey)
        {
            entry.compileSerial = m_compileSerial;
            entry.lastUsedFrame = m_currentFrame;
            return i;
        }
    }
    return kInvalidEntry;
}

gp::UInt32 RDGTransientAllocator::pushEntry(
    Entry&& entry, const RDGTransientPlacement& placement, const RDGTransientInterval& requirements
)
{
    entry.placement = placement;
    entry.size = requirements.size;
    entry.alignment = requirements.alignment;
    entry.lastUsedFrame = m_currentFrame;
    entry.compileSerial = m_compileSerial;
    m_entries.pushBack(std::move(entry));
    return static_cast<gp::UInt32>(m_entries.size() - 1u);
}

rhi::resource::Texture* RDGTransientAllocator::getTexture(const gp::UInt32 entry) const noexcept
{
    return m_entries[entry].texture.get();
}

rhi::resource::Buffer* RDGTransientAllocator::getBuffer(const gp::UInt32 entry) const noexcept
{
    return m_entries[entry].buffer.get();
}

bool RDGTransientAllocator::getRequirements(
    const rhi::resource::BufferDesc& desc, RDGTransientInterval& inOutInterval
) noexcept
{
    for (const Entry& entry: m_entries)
    {
        if (entry.buffer.isValid() && entry.bufferDesc == desc)
        {
            inOutInterval.size = entry.size;
            inOutInterval.alignment = entry.alignment;
            return true;
        }
    }
    if (!m_rhiAllocator.isValid())
    {
        return false;
    }
    const rhi::resource::BufferCreateDesc createDesc("TransientProbe", desc);
    const rhi::allocator::TransientAllocationRequirements requirements =
        m_rhiAllocator->getBufferRequirements(createDesc);
    inOutInterval.size = requirements.size;
    inOutInterval.alignment = requirements.alignment;
    return requirements.size != 0u;
}

RDGTransientPlacement RDGTransientAllocator::getPlacement(const gp::UInt32 entry) const noexcept
{
    return m_entries[entry].placement;
}

gp::UInt64 RDGTransientAllocator::getSize(const gp::UInt32 entry) const noexcept
{
    return m_entries[entry].size;
}

rhi::sync::TransientAliasingInfo
    RDGTransientAllocator::buildAcquire(const gp::UInt32 entry, gp::memory::IAllocator& arena) noexcept
{
    const Entry& acquired = m_entries[entry];
    gp::UInt32 overlapCount = 0u;
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(m_entries.size()); ++i)
    {
        const Entry& other = m_entries[i];
        overlapCount +=
            (i != entry && other.hasDiscarded && other.placement.heapIndex == acquired.placement.heapIndex &&
             areBytesOverlapping(acquired.placement.offset, acquired.size, other.placement.offset, other.size))
                ? 1u
                : 0u;
    }

    rhi::sync::TransientAliasingOverlap* overlaps = nullptr;
    if (!allocateArray(arena, overlapCount, overlaps))
    {
        return rhi::sync::TransientAliasingInfo{};
    }
    gp::UInt32 written = 0u;
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(m_entries.size()); ++i)
    {
        const Entry& other = m_entries[i];
        if (i != entry && other.hasDiscarded && other.placement.heapIndex == acquired.placement.heapIndex &&
            areBytesOverlapping(acquired.placement.offset, acquired.size, other.placement.offset, other.size))
        {
            if (other.texture.isValid())
            {
                ::new (overlaps + written++) rhi::sync::TransientAliasingOverlap(other.texture.get());
            }
            else
            {
                ::new (overlaps + written++) rhi::sync::TransientAliasingOverlap(other.buffer.get());
            }
        }
    }
    const gp::ConstVectorView<rhi::sync::TransientAliasingOverlap> overlapView(overlaps, overlapCount);
    return acquired.texture.isValid() ? rhi::sync::TransientAliasingInfo::acquire(acquired.texture.get(), overlapView)
                                      : rhi::sync::TransientAliasingInfo::acquire(acquired.buffer.get(), overlapView);
}

void RDGTransientAllocator::markDiscarded(const gp::UInt32 entry) noexcept
{
    m_entries[entry].hasDiscarded = true;
}

gp::UInt32 RDGTransientAllocator::getPlacedTextureCount() const noexcept
{
    return static_cast<gp::UInt32>(m_entries.size());
}

gp::UInt32 RDGTransientAllocator::getHeapCount() const noexcept
{
    return m_rhiAllocator.isValid() ? m_rhiAllocator->getHeapCount() : 0u;
}

}   // namespace gp::rdg
