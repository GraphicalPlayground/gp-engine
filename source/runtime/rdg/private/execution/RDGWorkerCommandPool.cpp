// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "execution/RDGWorkerCommandPool.hpp"
#include "diagnostics/AssertionMacros.hpp"

namespace gp::rdg
{

RDGWorkerCommandPool::RDGWorkerCommandPool(const gp::UInt32 workerSlotCount) noexcept
    : m_workerSlotCount(
          (workerSlotCount == 0u)                                    ? 1u
          : (workerSlotCount > gp::thread::kMaxJobSystemWorkerSlots) ? gp::thread::kMaxJobSystemWorkerSlots
                                                                     : workerSlotCount
      )
{
    m_slots = gp::makeUnique<WorkerSlot[]>(static_cast<gp::USize>(kMaxFramesInFlight) * m_workerSlotCount);
}

RDGWorkerCommandPool::~RDGWorkerCommandPool() noexcept = default;

void RDGWorkerCommandPool::beginFrame(const gp::UInt64 frameIndex) noexcept
{
    m_frameRow = static_cast<gp::UInt32>(frameIndex % kMaxFramesInFlight);
    for (gp::UInt32 worker = 0u; worker < m_workerSlotCount; ++worker)
    {
        WorkerSlot& slot = getSlot(worker);
        // Submitted lists already reset themselves after replay; this drops anything recorded but never submitted.
        for (gp::UInt32 i = 0u; i < slot.used; ++i)
        {
            slot.lists[i]->reset();
        }
        slot.used = 0u;
    }
}

rhi::command::CommandList& RDGWorkerCommandPool::acquire(const gp::UInt32 workerIndex) noexcept
{
    GP_CHECKF(
        workerIndex < m_workerSlotCount, "Worker index {} exceeds the pool's {} slots.", workerIndex, m_workerSlotCount
    );
    WorkerSlot& slot = getSlot(workerIndex);
    if (slot.used == slot.lists.size())
    {
        slot.lists.pushBack(gp::makeUnique<rhi::command::CommandList>());
    }
    return *slot.lists[slot.used++];
}

rhi::command::CommandList& RDGWorkerCommandPool::acquire(const gp::thread::JobContext& context) noexcept
{
    return acquire(context.workerIndex);
}

gp::UInt32 RDGWorkerCommandPool::getWorkerSlotCount() const noexcept
{
    return m_workerSlotCount;
}

gp::UInt32 RDGWorkerCommandPool::getAcquiredCount(const gp::UInt32 workerIndex) const noexcept
{
    return getSlot(workerIndex).used;
}

gp::UInt32 RDGWorkerCommandPool::getCreatedCount() const noexcept
{
    gp::UInt32 count = 0u;
    for (gp::UInt32 i = 0u; i < kMaxFramesInFlight * m_workerSlotCount; ++i)
    {
        count += static_cast<gp::UInt32>(m_slots[i].lists.size());
    }
    return count;
}

RDGWorkerCommandPool::WorkerSlot& RDGWorkerCommandPool::getSlot(const gp::UInt32 workerIndex) noexcept
{
    return m_slots[static_cast<gp::USize>(m_frameRow) * m_workerSlotCount + workerIndex];
}

const RDGWorkerCommandPool::WorkerSlot& RDGWorkerCommandPool::getSlot(const gp::UInt32 workerIndex) const noexcept
{
    return m_slots[static_cast<gp::USize>(m_frameRow) * m_workerSlotCount + workerIndex];
}

}   // namespace gp::rdg
