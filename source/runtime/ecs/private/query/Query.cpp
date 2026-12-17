// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "query/Query.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "threading/jobs/JobSystem.hpp"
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

UInt32 Query::getWorkerSlotCount(const gp::thread::JobSystem* const jobSystem) noexcept
{
    return (jobSystem != nullptr && jobSystem->isInitialized()) ? jobSystem->getTotalWorkerSlotCount() : 1u;
}

void Query::collectChunks(const ChangeVersion lastSeenVersion) noexcept
{
    refreshMatches();
    m_parallelChunks.clear();
    for (const Match& match: m_matches)
    {
        for (Chunk* const chunk: match.archetype->getChunks())
        {
            if (hasChanged(match, *chunk, lastSeenVersion))
            {
                m_parallelChunks.pushBack(ChunkRef{ match.archetype, chunk });
            }
        }
    }
}

void Query::dispatchChunks(
    gp::thread::JobSystem* const jobSystem, const gp::thread::ParallelForFunction runBatch, void* const userData
) noexcept
{
    const UInt32 chunkCount = static_cast<UInt32>(m_parallelChunks.size());
    if (chunkCount == 0u)
    {
        return;
    }

    // One chunk is not worth a job hop; neither is a job system that is not running.
    if (chunkCount > 1u && getWorkerSlotCount(jobSystem) > 1u)
    {
        // No serial retry on failure: some batches may already have run, and running them twice is worse.
        const gp::thread::JobSystemResult result = jobSystem->parallelFor(chunkCount, 1u, runBatch, userData);
        GP_ASSERT(result == gp::thread::JobSystemResult::Success, "Query::forEachChunkParallel: parallelFor failed.");
        static_cast<void>(result);
        return;
    }

    gp::thread::JobContext serial{};
    serial.jobSystem = jobSystem;
    runBatch(0u, chunkCount, userData, serial);
}

}   // namespace gp::ecs
