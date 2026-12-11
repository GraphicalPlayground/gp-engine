// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/BindlessTable.hpp"
#include "device/RHIGlobals.hpp"
#include "pipeline/SamplerState.hpp"
#include "RDGBase.hpp"
#include "views/DescriptorHandle.hpp"
#include "views/ShaderResourceView.hpp"

namespace gp::renderer
{

UInt32
    BindlessTable::registerTexture(const TextureHandle handle, const rhi::view::ShaderResourceView* const view) noexcept
{
    if (!handle.isValid() || view == nullptr)
    {
        return kInvalidBindlessIndex;
    }

    UInt32 bindlessIndex = kInvalidBindlessIndex;
    bool isSynthetic = false;

    const rhi::view::DescriptorHandle descriptorHandle = view->getBindlessHandle();
    if (descriptorHandle.isValid())
    {
        bindlessIndex = descriptorHandle.getIndex();
    }
    else if (!rhi::getRHIGlobals().supportsBindlessResources)
    {
        bindlessIndex = allocateSyntheticSlot();
        isSynthetic = true;
    }
    else
    {
        return kInvalidBindlessIndex;
    }

    const UInt32 handleIndex = handle.index;
    if (handleIndex >= static_cast<UInt32>(m_entries.size()))
    {
        m_entries.resize(static_cast<gp::USize>(handleIndex) + 1u);
    }

    SlotEntry& entry = m_entries[handleIndex];
    if (entry.isOccupied)
    {
        if (entry.isSynthetic)
        {
            deferFreeSyntheticSlot(entry.bindlessIndex);
        }
    }
    else
    {
        ++m_registeredCount;
    }

    entry.generation = handle.generation;
    entry.bindlessIndex = bindlessIndex;
    entry.isSynthetic = isSynthetic;
    entry.isOccupied = true;
    ++m_revision;
    return bindlessIndex;
}

void BindlessTable::unregisterTexture(const TextureHandle handle) noexcept
{
    if (!handle.isValid())
    {
        return;
    }

    const UInt32 handleIndex = handle.index;
    if (handleIndex >= static_cast<UInt32>(m_entries.size()))
    {
        return;
    }

    SlotEntry& entry = m_entries[handleIndex];
    if (!entry.isOccupied || entry.generation != handle.generation)
    {
        return;
    }

    if (entry.isSynthetic)
    {
        deferFreeSyntheticSlot(entry.bindlessIndex);
    }

    entry = SlotEntry{};
    if (m_registeredCount > 0u)
    {
        --m_registeredCount;
    }
    ++m_revision;
}

void BindlessTable::setFallbackTexture(const FallbackTexture fallback, const TextureHandle handle) noexcept
{
    if (fallback >= FallbackTexture::Count || !handle.isValid())
    {
        return;
    }

    const UInt32 handleIndex = handle.index;
    if (handleIndex >= static_cast<UInt32>(m_entries.size()))
    {
        return;
    }

    const SlotEntry& entry = m_entries[handleIndex];
    if (!entry.isOccupied || entry.generation != handle.generation)
    {
        return;
    }

    m_fallbackIndices[static_cast<UInt32>(fallback)] = entry.bindlessIndex;
    ++m_revision;
}

void BindlessTable::advanceFrame() noexcept
{
    ++m_frameIndex;
    for (gp::USize i = 0u; i < m_pendingSyntheticFrees.size();)
    {
        if (m_pendingSyntheticFrees[i].retireFrame > m_frameIndex)
        {
            ++i;
            continue;
        }
        m_freeSyntheticSlots.pushBack(m_pendingSyntheticFrees[i].slotIndex);
        m_pendingSyntheticFrees[i] = m_pendingSyntheticFrees.back();
        m_pendingSyntheticFrees.popBack();
    }
}

UInt32 BindlessTable::getTextureIndex(const TextureHandle handle, const FallbackTexture fallback) const noexcept
{
    if (handle.isValid())
    {
        const UInt32 handleIndex = handle.index;
        if (handleIndex < static_cast<UInt32>(m_entries.size()))
        {
            const SlotEntry& entry = m_entries[handleIndex];
            if (entry.isOccupied && entry.generation == handle.generation &&
                entry.bindlessIndex != kInvalidBindlessIndex)
            {
                return entry.bindlessIndex;
            }
        }
    }
    return getFallbackIndex(fallback);
}

UInt32 BindlessTable::getFallbackIndex(const FallbackTexture fallback) const noexcept
{
    const UInt32 slot = (fallback < FallbackTexture::Count) ? static_cast<UInt32>(fallback)
                                                            : static_cast<UInt32>(FallbackTexture::White);
    const UInt32 index = m_fallbackIndices[slot];
    return (index != kInvalidBindlessIndex) ? index : 0u;
}

bool BindlessTable::isRegistered(const TextureHandle handle) const noexcept
{
    if (!handle.isValid())
    {
        return false;
    }
    const UInt32 handleIndex = handle.index;
    if (handleIndex >= static_cast<UInt32>(m_entries.size()))
    {
        return false;
    }
    const SlotEntry& entry = m_entries[handleIndex];
    return entry.isOccupied && entry.generation == handle.generation && entry.bindlessIndex != kInvalidBindlessIndex;
}

UInt32 BindlessTable::getSamplerIndex(const rhi::pipeline::SamplerState* const sampler) noexcept
{
    if (sampler == nullptr)
    {
        return kInvalidBindlessIndex;
    }
    const rhi::view::DescriptorHandle handle = sampler->getBindlessHandle();
    return handle.isValid() ? handle.getIndex() : kInvalidBindlessIndex;
}

UInt64 BindlessTable::getRevision() const noexcept
{
    return m_revision;
}

UInt32 BindlessTable::getRegisteredTextureCount() const noexcept
{
    return m_registeredCount;
}

UInt32 BindlessTable::getPendingSlotReleaseCount() const noexcept
{
    return static_cast<UInt32>(m_pendingSyntheticFrees.size());
}

UInt32 BindlessTable::allocateSyntheticSlot() noexcept
{
    if (!m_freeSyntheticSlots.isEmpty())
    {
        const UInt32 recycled = m_freeSyntheticSlots.back();
        m_freeSyntheticSlots.popBack();
        return recycled;
    }
    return m_nextSyntheticSlot++;
}

void BindlessTable::deferFreeSyntheticSlot(const UInt32 slotIndex) noexcept
{
    if (slotIndex == kInvalidBindlessIndex)
    {
        return;
    }
    PendingSyntheticFree pending{};
    pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
    pending.slotIndex = slotIndex;
    m_pendingSyntheticFrees.pushBack(pending);
}

}   // namespace gp::renderer
