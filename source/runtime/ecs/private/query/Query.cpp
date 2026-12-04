// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "query/Query.hpp"
#include "world/World.hpp"

namespace gp::ecs
{

Query::Query(World& world, const QueryDesc& desc) noexcept
    : m_world(&world)
    , m_registry(&world.getComponents())
    , m_desc(desc)
{}

UInt32 Query::getEntityCount() noexcept
{
    refreshMatches();
    UInt32 count = 0u;
    for (const Match& match: m_matches)
    {
        count += match.archetype->getEntityCount();
    }
    return count;
}

UInt32 Query::getArchetypeCount() noexcept
{
    refreshMatches();
    return static_cast<UInt32>(m_matches.size());
}

void Query::refreshMatches() noexcept
{
    const gp::Vector<gp::UniquePtr<Archetype>>& archetypes = m_world->getArchetypes();
    const UInt32 archetypeCount = static_cast<UInt32>(archetypes.size());
    for (UInt32 index = m_archetypeEpoch; index < archetypeCount; ++index)
    {
        Archetype& archetype = *archetypes[index];
        if (!m_desc.matches(archetype.getSignature()))
        {
            continue;
        }

        UInt32 changedColumnMask = 0u;
        for (UInt32 column = 0u; column < archetype.getColumnCount(); ++column)
        {
            if (m_desc.changed.test(archetype.getColumns()[column].componentId))
            {
                changedColumnMask |= 1u << column;
            }
        }
        m_matches.pushBack(Match{ &archetype, changedColumnMask });
    }
    m_archetypeEpoch = archetypeCount;
}

ChangeVersion Query::getWriteVersion() const noexcept
{
    return m_world->getVersion();
}

}   // namespace gp::ecs
