// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGReadbackRing.hpp"
#include "builder/RDGBuilder.hpp"

namespace gp::rdg
{

bool RDGReadbackBufferRing::initialize(const gp::Name name, const gp::UInt32 slotBytes) noexcept
{
    release();
    if (slotBytes == 0u)
    {
        return false;
    }

    for (Slot& slot: m_slots)
    {
        if (!slot.readback.initialize(name))
        {
            release();
            return false;
        }
    }

    m_slotBytes = slotBytes;
    return true;
}

void RDGReadbackBufferRing::release() noexcept
{
    for (Slot& slot: m_slots)
    {
        slot.readback.release();
        slot.frameIndex = 0u;
    }
    m_slotBytes = 0u;
    m_writeIndex = 0u;
    m_pendingCount = 0u;
}

bool RDGReadbackBufferRing::isValid() const noexcept
{
    return m_slotBytes != 0u;
}

gp::UInt32 RDGReadbackBufferRing::getSlotBytes() const noexcept
{
    return m_slotBytes;
}

gp::UInt32 RDGReadbackBufferRing::getPendingCount() const noexcept
{
    return m_pendingCount;
}

RDGPassHandle RDGReadbackBufferRing::enqueue(
    RDGBuilder& builder, const RDGBufferHandle source, const gp::UInt64 sourceOffset
) noexcept
{
    Slot& slot = m_slots[m_writeIndex];
    const RDGPassHandle pass = slot.readback.enqueue(builder, source, sourceOffset, m_slotBytes);
    if (!pass.isValid())
    {
        return pass;
    }

    // A full ring overwrites its oldest unread slot, which is the one at the write cursor.
    if (m_pendingCount == kSlotCount)
    {
        --m_pendingCount;
    }
    slot.frameIndex = builder.getFrameIndex();
    m_writeIndex = (m_writeIndex + 1u) % kSlotCount;
    ++m_pendingCount;
    return pass;
}

bool RDGReadbackBufferRing::tryRead(
    const gp::UInt64 currentFrameIndex, const gp::VectorView<gp::UInt8> outBytes
) noexcept
{
    if (m_pendingCount == 0u || outBytes.size() < m_slotBytes)
    {
        return false;
    }

    const gp::UInt32 oldestIndex = (m_writeIndex + kSlotCount - m_pendingCount) % kSlotCount;
    Slot& oldest = m_slots[oldestIndex];
    if (currentFrameIndex < oldest.frameIndex + kReadLatencyFrames)
    {
        return false;
    }
    // The slot is freed even when the read fails: a slot whose graph never executed would block the ones behind it.
    --m_pendingCount;
    return oldest.readback.read(gp::VectorView<gp::UInt8>(outBytes.data(), m_slotBytes));
}

}   // namespace gp::rdg
