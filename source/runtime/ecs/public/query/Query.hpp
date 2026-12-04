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

    /// @brief Tests the archetypes added to the world since the last call.
    void refreshMatches() noexcept;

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
    UInt32 m_archetypeEpoch{ 0u };   //<! Number of world archetypes already tested.
};

}   // namespace gp::ecs
