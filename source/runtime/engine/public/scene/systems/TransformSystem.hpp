// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/BitArray.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "EcsTypes.hpp"
#include "EngineForward.hpp"
#include "query/Query.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::ecs
{
class World;
}   // namespace gp::ecs

namespace gp::engine
{

/// @brief Turns `LocalTransform` (+ `Parent`) into `WorldTransform`, touching only what changed.
/// @details Two passes per update:
///          1. Roots (`LocalTransform` without `Parent`): one pass over the chunks whose `LocalTransform` column
///             changed, `world = matrix(local)`, spread over the job system (`forEachChunkParallel`). Workers stage
///             the roots they recomputed in worker-indexed lists, merged into the dirty mask afterwards.
///          2. Children: a `(child, parent)` array sorted by depth, rebuilt only when a `Parent` column changes, so
///             every parent is final before its children. A child is recomputed when its own local changed or its
///             parent was recomputed this update.
///          Only `WorldTransform` is written, so its column version moves only in chunks that actually ran.
/// @note Call once per frame from the thread that owns the world, before any `WorldTransform` reader.
class GP_ENGINE_API TransformSystem final
{
public:
    /// @brief Builds the system's cached queries.
    /// @param[in,out] world World to update; must outlive the system.
    explicit TransformSystem(ecs::World& world) noexcept;

    /// @brief Gives the root pass a job system.
    /// @param[in] jobSystem Running job system, or `nullptr` to run on the calling thread.
    void setJobSystem(gp::thread::JobSystem* const jobSystem) noexcept;

    /// @brief Brings every `WorldTransform` up to date with the locals written since the last update.
    void update() noexcept;

private:
    /// @brief Entities one worker recomputed, padded to its own cache line so workers never share one.
    struct alignas(64) WorkerDirtyList
    {
        gp::Vector<ecs::Entity> entities;
    };

    /// @brief One child, ordered so that its parent comes first.
    struct ChildLink
    {
        ecs::Entity entity{};   //<! Child.
        ecs::Entity parent{};   //<! Its parent.
        UInt32 depth{ 0u };     //<! 1 for a child of a root.
    };

    /// @brief Collects every child and sorts them by depth.
    void rebuildChildren() noexcept;

    /// @brief Marks `entity` as recomputed this update.
    /// @param[in] entity Entity whose `WorldTransform` was written.
    void markDirty(const ecs::Entity entity) noexcept;

    /// @brief Checks whether `entity` was recomputed this update.
    /// @param[in] entity Entity to test.
    /// @return True if marked by `markDirty()`.
    [[nodiscard]] bool isDirty(const ecs::Entity entity) const noexcept;

private:
    ecs::World* m_world{ nullptr };
    ecs::Query m_changedRoots;                   //<! Roots whose local changed.
    ecs::Query m_changedChildLocals;             //<! Children whose local changed.
    ecs::Query m_changedParents;                 //<! Children whose `Parent` column changed (or moved chunk).
    ecs::Query m_allChildren;                    //<! Every child, for rebuilds.
    gp::Vector<ChildLink> m_children;            //<! Depth-sorted children.
    gp::BitArray<> m_dirty;                      //<! Indexed by entity index; cleared after each update.
    gp::Vector<WorkerDirtyList> m_workerDirty;   //<! Root-pass staging, indexed by worker slot, merged serially.
    gp::thread::JobSystem* m_jobSystem{ nullptr };
    ecs::ChangeVersion m_lastSeenVersion{ 0u };
};

}   // namespace gp::engine
