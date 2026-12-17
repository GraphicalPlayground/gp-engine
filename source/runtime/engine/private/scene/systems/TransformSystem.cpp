// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/systems/TransformSystem.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "scene/components/TransformComponents.hpp"
#include "world/World.hpp"

namespace gp::engine
{

namespace
{

/// @brief Deepest hierarchy walked when sorting; deeper chains (or a parent cycle) stop counting there.
constexpr UInt32 kMaxHierarchyDepth = 1024u;

/// @brief Converts a SIMD local transform to the row-major matrix the components store.
/// @param[in] local Rotation, translation and scale.
/// @return `T * R * S`.
[[nodiscard]] math::Matrix3x4F toMatrix(const LocalTransform& local) noexcept
{
    return math::Matrix3x4F::fromSimd(simd::matrixFromVQV(local.transform));
}

}   // namespace

TransformSystem::TransformSystem(ecs::World& world) noexcept
    : m_world(&world)
    , m_changedRoots(world.query<
                     ecs::With<const LocalTransform, WorldTransform>,
                     ecs::Without<Parent>,
                     ecs::Changed<LocalTransform>>())
    , m_changedChildLocals(world.query<ecs::With<const Parent, WorldTransform>, ecs::Changed<LocalTransform>>())
    , m_changedParents(world.query<ecs::With<const LocalTransform, WorldTransform>, ecs::Changed<Parent>>())
    , m_allChildren(world.query<ecs::With<const Parent, const LocalTransform, WorldTransform>>())
{}

void TransformSystem::setJobSystem(gp::thread::JobSystem* const jobSystem) noexcept
{
    m_jobSystem = jobSystem;
}

void TransformSystem::update() noexcept
{
    // A reparented child must be recomputed even if neither its local nor its new parent moved.
    bool hasParentChanged = false;
    m_changedParents.forEachChunk(
        m_lastSeenVersion,
        [this, &hasParentChanged](ecs::ChunkView& chunk) -> void
    {
        hasParentChanged = true;
        for (const ecs::Entity entity: chunk.getEntities())
        {
            markDirty(entity);
        }
    }
    );
    if (hasParentChanged)
    {
        rebuildChildren();
    }

    // Roots only need marking when some child may read them. Workers stage them; the bit mask is not thread-safe.
    const bool hasChildren = !m_children.isEmpty();
    m_workerDirty.resize(ecs::Query::getWorkerSlotCount(m_jobSystem));
    m_changedRoots.forEachChunkParallel(
        m_jobSystem,
        m_lastSeenVersion,
        [this, hasChildren](ecs::ChunkView& chunk, const UInt32 workerIndex) -> void
    {
        const gp::ConstVectorView<LocalTransform> locals = chunk.read<LocalTransform>();
        const gp::VectorView<WorldTransform> worlds = chunk.write<WorldTransform>();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            worlds[row].worldFromLocal = toMatrix(locals[row]);
        }
        if (hasChildren)
        {
            gp::Vector<ecs::Entity>& staged = m_workerDirty[workerIndex].entities;
            for (const ecs::Entity entity: chunk.getEntities())
            {
                staged.pushBack(entity);
            }
        }
    }
    );
    for (WorkerDirtyList& worker: m_workerDirty)
    {
        for (const ecs::Entity entity: worker.entities)
        {
            markDirty(entity);
        }
        worker.entities.clear();
    }

    if (hasChildren)
    {
        m_changedChildLocals.forEachChunk(
            m_lastSeenVersion,
            [this](ecs::ChunkView& chunk) -> void
        {
            for (const ecs::Entity entity: chunk.getEntities())
            {
                markDirty(entity);
            }
        }
        );

        // Depth order: a parent recomputed here is final before any of its children reads it.
        for (const ChildLink& link: m_children)
        {
            if (!isDirty(link.entity) && !isDirty(link.parent))
            {
                continue;
            }
            // A child that lost its `Parent` in a chunk since freed is a root now: the root pass owns it.
            const Parent* const parent = m_world->get<Parent>(link.entity);
            const LocalTransform* const local = m_world->get<LocalTransform>(link.entity);
            if (parent == nullptr || parent->entity != link.parent || local == nullptr)
            {
                continue;
            }
            const WorldTransform* const parentWorld = m_world->get<WorldTransform>(link.parent);
            const math::Matrix3x4F localMatrix = toMatrix(*local);
            const math::Matrix3x4F worldFromLocal =
                (parentWorld != nullptr) ? parentWorld->worldFromLocal * localMatrix : localMatrix;
            WorldTransform* const world = m_world->getMutable<WorldTransform>(link.entity);
            if (world != nullptr)
            {
                world->worldFromLocal = worldFromLocal;
                markDirty(link.entity);
            }
        }
    }

    m_dirty.clearAll();
    m_lastSeenVersion = m_world->getVersion();
}

void TransformSystem::rebuildChildren() noexcept
{
    m_children.clear();
    m_allChildren.forEachChunk(
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<Parent> parents = chunk.read<Parent>();
        const gp::ConstVectorView<ecs::Entity> entities = chunk.getEntities();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            ChildLink link{ entities[row], parents[row].entity, 1u };
            for (const Parent* ancestor = m_world->get<Parent>(link.parent);
                 ancestor != nullptr && link.depth < kMaxHierarchyDepth;
                 ancestor = m_world->get<Parent>(ancestor->entity))
            {
                ++link.depth;
            }
            m_children.pushBack(link);
        }
    }
    );
    m_children.sort(
        [](const ChildLink& lhs, const ChildLink& rhs) -> bool
    {
        return lhs.depth < rhs.depth;
    }
    );
}

void TransformSystem::markDirty(const ecs::Entity entity) noexcept
{
    if (entity.index >= m_dirty.size())
    {
        m_dirty.resize((entity.index + 1u) * 2u);
    }
    m_dirty[entity.index] = true;
}

bool TransformSystem::isDirty(const ecs::Entity entity) const noexcept
{
    return entity.index < m_dirty.size() && m_dirty[entity.index];
}

}   // namespace gp::engine
