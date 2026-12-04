// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "world/EntityCommandBuffer.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "threading/jobs/JobSystem.hpp"

namespace gp::ecs
{

namespace
{

/// @brief Bits of a placeholder index that hold the recording slot; the rest count creations within the slot.
constexpr UInt32 kPlaceholderSlotShift = 24u;

}   // namespace

static_assert(
    gp::thread::kMaxJobSystemWorkerSlots <= (1u << (32u - kPlaceholderSlotShift)), "Placeholder slot bits overflow."
);

EntityCommandBuffer::EntityCommandBuffer() noexcept
{
    m_streams.reserve(gp::thread::kMaxJobSystemWorkerSlots);
    for (UInt32 slot = 0u; slot < gp::thread::kMaxJobSystemWorkerSlots; ++slot)
    {
        m_streams.emplaceBack();
    }
}

Entity EntityCommandBuffer::create(const UInt32 sortKey) noexcept
{
    Stream& stream = getStream();
    const UInt32 slot = static_cast<UInt32>(&stream - m_streams.data());
    GP_ASSERT(stream.createdCount < (1u << kPlaceholderSlotShift), "Too many creations recorded in one slot.");

    // Generation 0 is never live in the entity slot map (live generations are odd), so this cannot alias an entity.
    const Entity placeholder{ (slot << kPlaceholderSlotShift) | stream.createdCount++, 0u };
    stream.commands.pushBack(EntityCommand{ sortKey, EntityCommandType::Create, placeholder, ComponentTypeInfo{}, 0u });
    return placeholder;
}

void EntityCommandBuffer::destroy(const UInt32 sortKey, const Entity entity) noexcept
{
    recordCommand(EntityCommand{ sortKey, EntityCommandType::Destroy, entity, ComponentTypeInfo{}, 0u });
}

UInt32 EntityCommandBuffer::getCommandCount() const noexcept
{
    UInt32 count = 0u;
    for (const Stream& stream: m_streams)
    {
        count += static_cast<UInt32>(stream.commands.size());
    }
    return count;
}

void EntityCommandBuffer::clear() noexcept
{
    for (Stream& stream: m_streams)
    {
        stream.commands.clear();
        stream.payload.clear();
        stream.createdCount = 0u;
    }
}

EntityCommandBuffer::Stream& EntityCommandBuffer::getStream() noexcept
{
    const UInt32 slot = gp::thread::JobSystem::getCurrentWorkerIndex();
    GP_ASSERT(slot < m_streams.size(), "Worker slot exceeds the buffer's slot count.");
    return m_streams[slot];
}

void EntityCommandBuffer::recordCommand(const EntityCommand& command) noexcept
{
    getStream().commands.pushBack(command);
}

void EntityCommandBuffer::recordAdd(
    const UInt32 sortKey, const Entity entity, const ComponentTypeInfo& component, const void* value
) noexcept
{
    Stream& stream = getStream();
    const UInt32 offset = static_cast<UInt32>(stream.payload.size());
    stream.payload.append(static_cast<const UInt8*>(value), component.size);
    stream.commands.pushBack(EntityCommand{ sortKey, EntityCommandType::Add, entity, component, offset });
}

}   // namespace gp::ecs
