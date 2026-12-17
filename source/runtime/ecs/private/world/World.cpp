// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "world/World.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/Memory.hpp"

namespace gp::ecs
{

World::World() noexcept
{
    const Archetype* const empty = findOrCreateArchetype(ComponentSet{});
    GP_ASSERT(empty != nullptr && empty->getId() == 0u, "The empty archetype must be archetype 0.");
}

World::~World() noexcept = default;

Entity World::create() noexcept
{
    Archetype& empty = *m_archetypes[0];
    const Entity entity = m_entities.emplace(EntityLocation{});
    const ChunkRow chunkRow = empty.addRow(entity, m_version);
    if (chunkRow.chunk == nullptr)
    {
        m_entities.erase(entity);
        return Entity::invalid();
    }

    *m_entities.get(entity) = EntityLocation{ &empty, chunkRow };
    return entity;
}

bool World::destroy(const Entity entity) noexcept
{
    const EntityLocation* const location = m_entities.get(entity);
    if (location == nullptr)
    {
        return false;
    }

    const EntityLocation removed = *location;
    recordDestroyedEntity(entity, removed.archetype->getSignature());
    const Entity moved = removed.archetype->removeRow(removed.chunkRow, m_version);
    if (moved.isValid())
    {
        m_entities.get(moved)->chunkRow = removed.chunkRow;
    }
    m_entities.erase(entity);
    return true;
}

bool World::isAlive(const Entity entity) const noexcept
{
    return m_entities.isValid(entity);
}

void World::playback(EntityCommandBuffer& buffer) noexcept
{
    struct CommandRef
    {
        const EntityCommand* command;
        const UInt8* payload;
    };

    // Slot-major concatenation + stable sort: equal keys keep their recording order, whatever thread ran which job.
    gp::Vector<CommandRef> ordered;
    ordered.reserve(buffer.getCommandCount());
    for (const EntityCommandBuffer::Stream& stream: buffer.m_streams)
    {
        for (const EntityCommand& command: stream.commands)
        {
            ordered.pushBack(CommandRef{ &command, stream.payload.data() });
        }
    }
    ordered.stableSort(
        [](const CommandRef& lhs, const CommandRef& rhs) -> bool
    {
        return lhs.command->sortKey < rhs.command->sortKey;
    }
    );

    gp::Map<UInt32, Entity> createdByPlaceholder;
    const auto resolve = [&createdByPlaceholder](const Entity entity) -> Entity
    {
        if (entity.generation != 0u)
        {
            return entity;
        }
        const Entity* const created = createdByPlaceholder.findPtr(entity.index);
        return created != nullptr ? *created : Entity::invalid();
    };

    for (const CommandRef& ref: ordered)
    {
        const EntityCommand& command = *ref.command;
        switch (command.type)
        {
        case EntityCommandType::Create:
            createdByPlaceholder.insert(command.entity.index, create());
            break;
        case EntityCommandType::Destroy:
            destroy(resolve(command.entity));
            break;
        case EntityCommandType::Add:
        {
            void* const slot = addComponent(resolve(command.entity), m_components.registerComponent(command.component));
            if (slot != nullptr)
            {
                gp::memory::copyMemory(slot, ref.payload + command.payloadOffset, command.component.size);
            }
            break;
        }
        case EntityCommandType::Remove:
            removeComponent(resolve(command.entity), m_components.find(command.component.nameHash));
            break;
        default:
            break;
        }
    }

    buffer.clear();
}

ChangeVersion World::getVersion() const noexcept
{
    return m_version;
}

void World::incrementVersion() noexcept
{
    // 0 means "never written / never seen"; skip it when the counter wraps.
    ++m_version;
    if (m_version == 0u)
    {
        m_version = 1u;
    }
}

UInt32 World::getEntityCount() const noexcept
{
    return static_cast<UInt32>(m_entities.size());
}

const ComponentRegistry& World::getComponents() const noexcept
{
    return m_components;
}

const gp::Vector<gp::UniquePtr<Archetype>>& World::getArchetypes() const noexcept
{
    return m_archetypes;
}

void* World::addComponent(const Entity entity, const ComponentId componentId) noexcept
{
    if (componentId == kInvalidComponentId)
    {
        return nullptr;
    }

    const EntityLocation* const location = m_entities.get(entity);
    if (location == nullptr)
    {
        return nullptr;
    }

    Archetype& source = *location->archetype;
    if (source.getSignature().test(componentId))
    {
        return getComponentMutable(entity, componentId);
    }

    ArchetypeEdge& edge = source.getEdge(componentId);
    if (edge.add == nullptr)
    {
        ComponentSet signature = source.getSignature();
        signature.set(componentId);
        edge.add = findOrCreateArchetype(signature);
        if (edge.add == nullptr)
        {
            return nullptr;
        }
        edge.add->getEdge(componentId).remove = &source;
    }

    Archetype& target = *edge.add;
    if (!moveEntity(entity, target))
    {
        return nullptr;
    }

    // `moveEntity` stamped the new row's chunk with the current version; the caller writes the value next.
    const EntityLocation& moved = *m_entities.get(entity);
    const UInt32 column = target.findColumn(componentId);
    UInt8* const data = static_cast<UInt8*>(target.getColumnData(*moved.chunkRow.chunk, column));
    return data + static_cast<USize>(moved.chunkRow.row) * target.getColumns()[column].size;
}

bool World::removeComponent(const Entity entity, const ComponentId componentId) noexcept
{
    if (componentId == kInvalidComponentId)
    {
        return false;
    }

    const EntityLocation* const location = m_entities.get(entity);
    if (location == nullptr || !location->archetype->getSignature().test(componentId))
    {
        return false;
    }

    Archetype& source = *location->archetype;
    ArchetypeEdge& edge = source.getEdge(componentId);
    if (edge.remove == nullptr)
    {
        ComponentSet signature = source.getSignature();
        signature.clearBit(componentId);
        edge.remove = findOrCreateArchetype(signature);
        edge.remove->getEdge(componentId).add = &source;
    }

    if (!moveEntity(entity, *edge.remove))
    {
        return false;
    }
    if (m_trackedRemovals.test(componentId))
    {
        m_removalLogs.findPtr(componentId)->pushBack(entity);
    }
    return true;
}

void World::trackRemovals(const ComponentId componentId) noexcept
{
    if (componentId == kInvalidComponentId || m_trackedRemovals.test(componentId))
    {
        return;
    }
    m_trackedRemovals.set(componentId);
    m_removalLogs.insert(componentId, gp::Vector<Entity>{});
}

void World::consumeRemovals(const ComponentId componentId, gp::Vector<Entity>& outEntities) noexcept
{
    outEntities.clear();
    if (componentId == kInvalidComponentId || !m_trackedRemovals.test(componentId))
    {
        return;
    }
    // Swap keeps both buffers' capacity: steady-state draining allocates nothing.
    gp::Vector<Entity>& log = *m_removalLogs.findPtr(componentId);
    log.swap(outEntities);
}

void World::recordDestroyedEntity(const Entity entity, const ComponentSet& signature) noexcept
{
    for (USize componentId = m_trackedRemovals.findFirstSet(); componentId != ComponentSet::npos;
         componentId = m_trackedRemovals.findFirstSet(componentId + 1u))
    {
        if (signature.test(componentId))
        {
            m_removalLogs.findPtr(static_cast<ComponentId>(componentId))->pushBack(entity);
        }
    }
}

const void* World::getComponent(const Entity entity, const ComponentId componentId) const noexcept
{
    if (componentId == kInvalidComponentId)
    {
        return nullptr;
    }

    const EntityLocation* const location = m_entities.get(entity);
    if (location == nullptr)
    {
        return nullptr;
    }

    const Archetype& archetype = *location->archetype;
    const UInt32 column = archetype.findColumn(componentId);
    if (column == Archetype::kInvalidColumn)
    {
        return nullptr;
    }

    const UInt8* const data = static_cast<const UInt8*>(archetype.getColumnData(*location->chunkRow.chunk, column));
    return data + static_cast<USize>(location->chunkRow.row) * archetype.getColumns()[column].size;
}

void* World::getComponentMutable(const Entity entity, const ComponentId componentId) noexcept
{
    const void* const value = getComponent(entity, componentId);
    if (value == nullptr)
    {
        return nullptr;
    }

    const EntityLocation& location = *m_entities.get(entity);
    location.chunkRow.chunk->markColumnWritten(location.archetype->findColumn(componentId), m_version);
    return const_cast<void*>(value);
}

Archetype* World::findOrCreateArchetype(const ComponentSet& signature) noexcept
{
    if (const ArchetypeId* const id = m_archetypeIdsBySignature.findPtr(signature))
    {
        return m_archetypes[*id].get();
    }

    if (signature.countSetBits() > kMaxComponentsPerArchetype)
    {
        return nullptr;
    }

    const ArchetypeId id = static_cast<ArchetypeId>(m_archetypes.size());
    m_archetypes.pushBack(gp::makeUnique<Archetype>(id, signature, m_components, m_chunkAllocator));
    m_archetypeIdsBySignature.insert(signature, id);
    return m_archetypes.back().get();
}

bool World::moveEntity(const Entity entity, Archetype& target) noexcept
{
    const EntityLocation source = *m_entities.get(entity);
    const ChunkRow destination = target.addRow(entity, m_version);
    if (destination.chunk == nullptr)
    {
        return false;
    }

    // Copy every column both archetypes share; a column only the target has is written by the caller.
    const Archetype& sourceArchetype = *source.archetype;
    for (UInt32 targetColumn = 0u; targetColumn < target.getColumnCount(); ++targetColumn)
    {
        const ArchetypeColumn& column = target.getColumns()[targetColumn];
        const UInt32 sourceColumn = sourceArchetype.findColumn(column.componentId);
        if (sourceColumn == Archetype::kInvalidColumn)
        {
            continue;
        }

        UInt8* const to = static_cast<UInt8*>(target.getColumnData(*destination.chunk, targetColumn));
        const UInt8* const from =
            static_cast<const UInt8*>(sourceArchetype.getColumnData(*source.chunkRow.chunk, sourceColumn));
        gp::memory::copyMemory(
            to + static_cast<USize>(destination.row) * column.size,
            from + static_cast<USize>(source.chunkRow.row) * column.size,
            column.size
        );
    }

    const Entity moved = source.archetype->removeRow(source.chunkRow, m_version);
    if (moved.isValid())
    {
        m_entities.get(moved)->chunkRow = source.chunkRow;
    }
    *m_entities.get(entity) = EntityLocation{ &target, destination };
    return true;
}

}   // namespace gp::ecs
