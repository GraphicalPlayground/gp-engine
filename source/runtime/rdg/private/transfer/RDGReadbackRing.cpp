// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGReadbackRing.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListBase.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "transfer/RDGCopyPasses.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Copies `numBytes` of a retired slot buffer into CPU memory.
/// @details The only place the ring touches the RHI's CPU mapping: swapping it for an asynchronous readback API
///          changes nothing else in the ring.
/// @param[in] buffer Slot buffer whose writing frame has retired.
/// @param[in] numBytes Bytes to copy.
/// @param[out] outBytes Destination of at least `numBytes` bytes.
/// @return True if the buffer could be mapped.
[[nodiscard]] bool
    copySlotToCpu(rhi::resource::Buffer* const buffer, const gp::UInt32 numBytes, gp::UInt8* const outBytes) noexcept
{
    // shortcut: a ReadOnly lock stalls on the GPU on discrete adapters (staging copy + wait), switch to the RHI's
    // asynchronous staging readback when RHI-BASE-MEMORY Phase 3 lands.
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const void* const mapped = cmdList.lockBuffer(buffer, 0u, numBytes, rhi::resource::ResourceLockMode::ReadOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(outBytes, mapped, numBytes);
    cmdList.unlockBuffer(buffer);
    return true;
}

}   // namespace

bool RDGReadbackBufferRing::initialize(
    rhi::command::CommandListBase& cmdList, const gp::Name name, const gp::UInt32 slotBytes
) noexcept
{
    release();
    if (slotBytes == 0u)
    {
        return false;
    }

    const rhi::resource::BufferCreateDesc desc =
        rhi::resource::BufferCreateDesc::create(
            name.baseView(),
            slotBytes,
            0u,
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::KeepCPUAccessible
        )
            .setInitialState(rhi::sync::ResourceAccess::CopyDest);
    for (Slot& slot: m_slots)
    {
        slot.buffer = cmdList.createBuffer(desc);
        if (!slot.buffer.isValid())
        {
            release();
            return false;
        }
    }

    m_name = name;
    m_slotBytes = slotBytes;
    return true;
}

void RDGReadbackBufferRing::release() noexcept
{
    for (Slot& slot: m_slots)
    {
        slot.buffer.reset();
        slot.frameIndex = 0u;
    }
    m_name = gp::Name{};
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

RDGBufferHandle RDGReadbackBufferRing::importNextSlot(RDGBuilder& builder) noexcept
{
    if (!isValid())
    {
        return RDGBufferHandle::invalid();
    }

    Slot& slot = m_slots[m_writeIndex];
    const RDGBufferHandle handle = builder.importExternalBuffer(
        m_name, slot.buffer.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::CopyDest
    );
    if (!handle.isValid())
    {
        return RDGBufferHandle::invalid();
    }

    // A full ring overwrites its oldest unread slot, which is the one at the write cursor.
    if (m_pendingCount == kSlotCount)
    {
        --m_pendingCount;
    }
    slot.frameIndex = builder.getFrameIndex();
    m_writeIndex = (m_writeIndex + 1u) % kSlotCount;
    ++m_pendingCount;
    return handle;
}

RDGPassHandle RDGReadbackBufferRing::enqueue(
    RDGBuilder& builder, const RDGBufferHandle source, const gp::UInt64 sourceOffset
) noexcept
{
    const RDGBufferNode* const sourceNode = builder.getBufferNode(source);
    if (!isValid() || sourceNode == nullptr || sourceOffset > sourceNode->desc.size ||
        m_slotBytes > sourceNode->desc.size - sourceOffset)
    {
        return RDGPassHandle::invalid();
    }

    const RDGBufferHandle slot = importNextSlot(builder);
    if (!slot.isValid())
    {
        return RDGPassHandle::invalid();
    }
    return addCopyBufferPass(builder, source, sourceOffset, slot, 0u, m_slotBytes);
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
    if (!copySlotToCpu(oldest.buffer.get(), m_slotBytes, outBytes.data()))
    {
        return false;
    }
    --m_pendingCount;
    return true;
}

}   // namespace gp::rdg
