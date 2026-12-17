// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "EcsTypes.hpp"
#include "maths/base/Bitwise.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "storage/Archetype.hpp"
#include "storage/Chunk.hpp"
#include "threading/jobs/JobSystemForward.hpp"
#include "threading/jobs/JobSystemTypes.hpp"
#include <type_traits>
#include <utility>

namespace gp::ecs
{

class World;

/// @brief Cached list of the archetypes matching a `QueryDesc`, iterated chunk by chunk.
/// @details Created by `World::query<With<...>, Without<...>, Changed<...>>()` and meant to be kept by a system across
///          frames:
///          - **Epoch-invalidated cache:** archetypes are only ever appended to the world, so the archetype count is an
///            epoch. When it grew since the last iteration, only the new archetypes are tested; a stable world pays
///            nothing for matching.
///          - **Change filter:** for each matched archetype the `Changed` columns are precomputed as a bit mask over
///            its (at most 32) columns. A chunk is visited if any of those columns has a version newer than the
///            caller's `lastSeenVersion`; untouched chunks are skipped without reading a single row.
///          A typical consumer stores `world.getVersion()` after each pass and passes it back next frame.
/// @note The world must outlive the query. Structural changes inside the callback are forbidden (they move rows
///       under the iteration); record them in an `EntityCommandBuffer` instead.
class GP_ECS_API Query final
{
public:
    /// @brief Builds a query; prefer `World::query<...>()`, which resolves the filter types.
    /// @param[in] world World to iterate.
    /// @param[in] desc Resolved filter.
    Query(World& world, const QueryDesc& desc) noexcept;

    /// @brief Visits every chunk matching the filter, ignoring `Changed`.
    /// @tparam InFunc Callable as `void(ChunkView&)`.
    /// @param[in] func Callback run once per chunk.
    template <typename InFunc>
    void forEachChunk(InFunc&& func) noexcept
    {
        forEachChunk(ChangeVersion{ 0u }, std::forward<InFunc>(func));
    }

    /// @brief Visits every matching chunk with a `Changed` column written after `lastSeenVersion`.
    /// @tparam InFunc Callable as `void(ChunkView&)`.
    /// @param[in] lastSeenVersion World version the caller already processed; `0` visits every chunk.
    /// @param[in] func Callback run once per visited chunk.
    template <typename InFunc>
    void forEachChunk(const ChangeVersion lastSeenVersion, InFunc&& func) noexcept
    {
        refreshMatches();
        const ChangeVersion writeVersion = getWriteVersion();
        for (const Match& match: m_matches)
        {
            for (Chunk* const chunk: match.archetype->getChunks())
            {
                if (!hasChanged(match, *chunk, lastSeenVersion))
                {
                    continue;
                }
                ChunkView view(*m_registry, *match.archetype, *chunk, writeVersion);
                func(view);
            }
        }
    }

    /// @brief Visits every matching chunk with a `Changed` column newer than `lastSeenVersion`, spread over the job
    ///        system's workers, and returns once all of them ran.
    /// @details Two steps:
    ///          1. **Flatten** (calling thread): the dirty `(archetype, chunk)` pairs are gathered into one array, so a
    ///             batch is a plain index range and archetype boundaries never unbalance the split.
    ///          2. **Dispatch**: `JobSystem::parallelFor` runs one-chunk-minimum batches. The callback receives the
    ///             executing `workerIndex` (`0 .. getWorkerSlotCount(jobSystem) - 1`), so it can append into
    ///             worker-indexed scratch buffers or `EntityCommandBuffer` slots without any lock.
    ///          A chunk is visited by exactly one batch: writing through `ChunkView::write()` is race-free. Without a
    ///          running job system the chunks are visited on the calling thread with `workerIndex == 0`.
    /// @note Structural changes are forbidden in the callback (record them). Reading other entities through the world
    ///       is safe; writing them is not.
    /// @tparam InFunc Callable as `void(ChunkView&, UInt32 workerIndex)`.
    /// @param[in] jobSystem Job system to spread the batches over, or `nullptr` to run serially.
    /// @param[in] lastSeenVersion World version the caller already processed; `0` visits every chunk.
    /// @param[in] func Callback run once per visited chunk, possibly concurrently with itself.
    template <typename InFunc>
    void forEachChunkParallel(
        gp::thread::JobSystem* const jobSystem, const ChangeVersion lastSeenVersion, InFunc&& func
    ) noexcept
    {
        using FuncType = std::remove_reference_t<InFunc>;

        struct BatchContext
        {
            Query* query;
            FuncType* func;
            ChangeVersion writeVersion;
        };

        collectChunks(lastSeenVersion);
        BatchContext context{ this, &func, getWriteVersion() };
        const gp::thread::ParallelForFunction runBatch = [](const UInt32 startIndex,
                                                            const UInt32 count,
                                                            void* const userData,
                                                            const gp::thread::JobContext& job) -> void
        {
            const BatchContext& batch = *static_cast<const BatchContext*>(userData);
            for (UInt32 index = startIndex; index < startIndex + count; ++index)
            {
                const ChunkRef& ref = batch.query->m_parallelChunks[index];
                ChunkView view(*batch.query->m_registry, *ref.archetype, *ref.chunk, batch.writeVersion);
                (*batch.func)(view, job.workerIndex);
            }
        };
        dispatchChunks(jobSystem, runBatch, &context);
    }

    /// @brief Returns how many worker slots `forEachChunkParallel` may report, to size worker-indexed scratch.
    /// @param[in] jobSystem Job system passed to `forEachChunkParallel`, or `nullptr`.
    /// @return `jobSystem->getTotalWorkerSlotCount()` when it is running, otherwise 1.
    [[nodiscard]] static UInt32 getWorkerSlotCount(const gp::thread::JobSystem* const jobSystem) noexcept;

    /// @brief Counts the entities in every matching archetype (the `Changed` filter is ignored).
    /// @return Entity count.
    [[nodiscard]] UInt32 getEntityCount() noexcept;

    /// @brief Returns the number of matched archetypes, after bringing the cache up to date.
    /// @return Matched archetype count.
    [[nodiscard]] UInt32 getArchetypeCount() noexcept;

private:
    /// @brief A matched archetype and the columns its `Changed` filter watches.
    struct Match
    {
        Archetype* archetype{ nullptr };
        UInt32 changedColumnMask{ 0u };   //<! Bit `i` set if column `i` is in `QueryDesc::changed`.
    };

    /// @brief One chunk selected for a parallel pass.
    struct ChunkRef
    {
        Archetype* archetype{ nullptr };
        Chunk* chunk{ nullptr };
    };

    /// @brief Tests the archetypes added to the world since the last call.
    void refreshMatches() noexcept;

    /// @brief Fills `m_parallelChunks` with every matching chunk changed after `lastSeenVersion`.
    /// @param[in] lastSeenVersion Change filter threshold.
    void collectChunks(const ChangeVersion lastSeenVersion) noexcept;

    /// @brief Runs `runBatch` over `[0, m_parallelChunks.size())`, in parallel when `jobSystem` is running.
    /// @param[in] jobSystem Job system, or `nullptr` for the calling thread.
    /// @param[in] runBatch Batch callback.
    /// @param[in] userData Passed to `runBatch`.
    void dispatchChunks(
        gp::thread::JobSystem* const jobSystem, const gp::thread::ParallelForFunction runBatch, void* const userData
    ) noexcept;

    /// @brief Returns the world version that `ChunkView::write()` stamps.
    [[nodiscard]] ChangeVersion getWriteVersion() const noexcept;

    /// @brief Applies the change filter to one chunk.
    /// @return True if the query has no `Changed` filter or one watched column is newer than `lastSeenVersion`.
    [[nodiscard]] static bool
        hasChanged(const Match& match, const Chunk& chunk, const ChangeVersion lastSeenVersion) noexcept
    {
        if (match.changedColumnMask == 0u)
        {
            return true;
        }
        for (UInt32 mask = match.changedColumnMask; mask != 0u; mask &= mask - 1u)
        {
            const UInt32 column = gp::math::countTrailingZeros(mask);
            if (isVersionNewer(chunk.columnVersions[column], lastSeenVersion))
            {
                return true;
            }
        }
        return false;
    }

private:
    World* m_world{ nullptr };
    const ComponentRegistry* m_registry{ nullptr };
    QueryDesc m_desc;
    gp::Vector<Match> m_matches;
    gp::Vector<ChunkRef> m_parallelChunks;   //<! Flattened chunk list of the running parallel pass.
    UInt32 m_archetypeEpoch{ 0u };           //<! Number of world archetypes already tested.
};

}   // namespace gp::ecs
