// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "component/ComponentRegistry.hpp"
#include "component/ComponentSet.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "EcsTypes.hpp"
#include "entity/EntityRegistry.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "query/Query.hpp"
#include "query/QueryDesc.hpp"
#include "storage/Archetype.hpp"
#include "storage/ChunkAllocator.hpp"
#include "world/EntityCommandBuffer.hpp"

namespace gp::ecs
{

/// @brief Owns every entity, archetype and chunk of one simulation, and the version counter that drives change
///        detection.
/// @details Entity lifecycle:
///          - `create()` puts the entity in the empty archetype (no components, only its entity column).
///          - `add<T>()` / `remove<T>()` move the entity to the archetype with one more or one less component. The move
///            copies every shared column with `memcpy`, then swap-removes the old row. The destination archetype is
///            cached on the source archetype (`ArchetypeEdge`) so the next identical transition skips the signature
///            lookup.
///          - `destroy()` swap-removes the row and frees the slot; every handle still held to it goes stale.
///          Change detection: `getMutable<T>()` stamps the touched chunk column with `getVersion()`. Call
///          `incrementVersion()` before **each system** runs (a global system-version model), and let a
///          `Changed` consumer remember the version it ran at. Bumping only once per frame is not enough: a system that
///          writes after the consumer in the same frame stamps the version the consumer already recorded, and the
///          consumer never sees that write.
/// @note Not thread-safe. Structural calls (`create`, `destroy`, `add`, `remove`) must run on one thread; jobs record
///       them in an `EntityCommandBuffer` instead.
class GP_ECS_API World final
{
public:
    /// @brief Builds a world with only the empty archetype; versions start at 1 so "last seen 0" sees everything.
    World() noexcept;

    /// @brief Copying and moving are disabled; chunks and entity records point into this world.
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    /// @brief Releases every archetype and chunk.
    ~World() noexcept;

    /// @brief Creates an entity with no components.
    /// @return The new entity, or an invalid entity if a chunk could not be allocated.
    [[nodiscard]] Entity create() noexcept;

    /// @brief Destroys an entity and all its components.
    /// @param[in] entity Entity to destroy.
    /// @return True if the entity was alive; false for a stale or invalid handle.
    bool destroy(const Entity entity) noexcept;

    /// @brief Checks whether a handle refers to a live entity.
    /// @param[in] entity Handle to test.
    /// @return True if the entity exists and the handle's generation is current.
    [[nodiscard]] bool isAlive(const Entity entity) const noexcept;

    /// @brief Registers `T` in this world, or returns its id. `add<T>` does it implicitly.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @return Id of `T`, or `kInvalidComponentId` once `kMaxComponents` types are registered.
    template <IsComponent T>
    ComponentId registerComponent() noexcept
    {
        return m_components.registerComponent<T>();
    }

    /// @brief Adds `T` to an entity, or overwrites its value if the entity already has it.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] entity Target entity.
    /// @param[in] value Value to store.
    /// @return True on success; false for a dead entity, a full registry, a full archetype or an allocation failure.
    template <IsComponent T>
    bool add(const Entity entity, const T& value = T{}) noexcept
    {
        void* const slot = addComponent(entity, m_components.registerComponent<T>());
        if (slot == nullptr)
        {
            return false;
        }
        *static_cast<T*>(slot) = value;
        return true;
    }

    /// @brief Removes `T` from an entity.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] entity Target entity.
    /// @return True if the entity was alive and had `T`.
    template <IsComponent T>
    bool remove(const Entity entity) noexcept
    {
        return removeComponent(entity, m_components.find<T>());
    }

    /// @brief Checks whether an entity has `T`.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] entity Entity to test.
    /// @return True if the entity is alive and has `T`.
    template <IsComponent T>
    [[nodiscard]] bool has(const Entity entity) const noexcept
    {
        return getComponent(entity, m_components.find<T>()) != nullptr;
    }

    /// @brief Reads a component without marking it changed.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] entity Entity to read from.
    /// @return Pointer to the value, or `nullptr` if the entity is dead or lacks `T`. Invalidated by the next
    ///         structural change.
    template <IsComponent T>
    [[nodiscard]] const T* get(const Entity entity) const noexcept
    {
        return static_cast<const T*>(getComponent(entity, m_components.find<T>()));
    }

    /// @brief Gives write access to a component and stamps its chunk column with the current version.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] entity Entity to write to.
    /// @return Pointer to the value, or `nullptr` if the entity is dead or lacks `T`. Invalidated by the next
    ///         structural change.
    template <IsComponent T>
    [[nodiscard]] T* getMutable(const Entity entity) noexcept
    {
        return static_cast<T*>(getComponentMutable(entity, m_components.find<T>()));
    }

    /// @brief Builds a query from filter types, registering every component they name.
    /// @details Example: `world.query<With<const WorldTransform>, Without<Disabled>, Changed<WorldTransform>>()`.
    /// @tparam InFilters Any number of `With<...>`, `Without<...>` and `Changed<...>`.
    /// @return A query to keep across frames; it must not outlive the world.
    template <typename... InFilters>
    [[nodiscard]] Query query() noexcept
    {
        QueryDesc desc;
        (InFilters::appendTo(m_components, desc), ...);
        return Query(*this, desc);
    }

    /// @brief Starts logging every entity that loses `T`, by `remove<T>()` or by `destroy()`.
    /// @details Removal log: a consumer mirroring `T` elsewhere (a render instance, a physics body) drains the log
    ///          with `consumeRemovals<T>()` instead of polling `isAlive()` on everything it mirrors. Only removals made
    ///          after this call are logged; calling it again changes nothing.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    template <IsComponent T>
    void trackRemovals() noexcept
    {
        trackRemovals(m_components.registerComponent<T>());
    }

    /// @brief Moves the entities that lost `T` since the last call into `outEntities`, in removal order.
    /// @details An entity appears once per removal: removed, re-added and removed again in one frame, it appears
    ///          twice. A destroyed entity's handle is stale; a live one (component removed) still resolves.
    /// @note One consumer per component: draining empties the log for every reader.
    /// @tparam T Type passed to `trackRemovals<T>()`.
    /// @param[out] outEntities Cleared, then filled with the logged entities.
    template <IsComponent T>
    void consumeRemovals(gp::Vector<Entity>& outEntities) noexcept
    {
        consumeRemovals(m_components.find<T>(), outEntities);
    }

    /// @brief Applies every command recorded in `buffer`, in sort-key order, then clears it.
    /// @details Call at a sync point, when no job is recording into `buffer` or iterating this world.
    /// @param[in,out] buffer Recorded commands; empty on return.
    void playback(EntityCommandBuffer& buffer) noexcept;

    /// @brief Returns the current world version, stamped on every column written from now on.
    /// @return Version, at least 1.
    [[nodiscard]] ChangeVersion getVersion() const noexcept;

    /// @brief Advances the world version; call before each system update. Wraps past 0, which stays "never".
    void incrementVersion() noexcept;

    /// @brief Returns the number of live entities.
    /// @return Entity count.
    [[nodiscard]] UInt32 getEntityCount() const noexcept;

    /// @brief Returns the component registry of this world.
    /// @return Registry.
    [[nodiscard]] const ComponentRegistry& getComponents() const noexcept;

    /// @brief Returns every archetype, indexed by `ArchetypeId`. Archetypes are only ever added, never removed.
    /// @return Archetype list; its size is the epoch that query caches compare against.
    [[nodiscard]] const gp::Vector<gp::UniquePtr<Archetype>>& getArchetypes() const noexcept;

private:
    /// @brief Moves an entity to `componentId`'s add-neighbor archetype, or finds the column if it already has it.
    /// @return The column slot of the component for the entity, or `nullptr` on failure.
    void* addComponent(const Entity entity, const ComponentId componentId) noexcept;

    /// @brief Moves an entity to `componentId`'s remove-neighbor archetype.
    /// @return True if the entity was alive and had the component.
    bool removeComponent(const Entity entity, const ComponentId componentId) noexcept;

    /// @brief Starts the removal log of one component.
    /// @param[in] componentId Component to log; `kInvalidComponentId` is ignored.
    void trackRemovals(const ComponentId componentId) noexcept;

    /// @brief Drains the removal log of one component.
    /// @param[in] componentId Component whose log is drained; untracked or invalid ids yield nothing.
    /// @param[out] outEntities Cleared, then filled with the logged entities.
    void consumeRemovals(const ComponentId componentId, gp::Vector<Entity>& outEntities) noexcept;

    /// @brief Logs a destroyed entity under every tracked component of its archetype.
    /// @param[in] entity Entity being destroyed (still alive when called).
    /// @param[in] signature Components the entity had.
    void recordDestroyedEntity(const Entity entity, const ComponentSet& signature) noexcept;

    /// @brief Locates a component value of an entity.
    /// @return Pointer to the value, or `nullptr`.
    const void* getComponent(const Entity entity, const ComponentId componentId) const noexcept;

    /// @brief Locates a component value of an entity and stamps its column with the current version.
    /// @return Pointer to the value, or `nullptr`.
    void* getComponentMutable(const Entity entity, const ComponentId componentId) noexcept;

    /// @brief Returns the archetype with exactly `signature`, creating it on first use.
    /// @return The archetype, or `nullptr` if the signature exceeds `kMaxComponentsPerArchetype`.
    Archetype* findOrCreateArchetype(const ComponentSet& signature) noexcept;

    /// @brief Moves an entity's row to `target`, copying every component both archetypes share.
    /// @return False if `target` could not allocate a chunk; the entity is then left untouched.
    bool moveEntity(const Entity entity, Archetype& target) noexcept;

private:
    ComponentRegistry m_components;
    ChunkAllocator m_chunkAllocator;
    EntityRegistry m_entities;
    gp::Vector<gp::UniquePtr<Archetype>> m_archetypes;        //<! After the allocator, so archetypes free chunks first.
    gp::Map<ComponentSet, ArchetypeId> m_archetypeIdsBySignature;
    ComponentSet m_trackedRemovals{};                         //<! Components whose removals are logged.
    gp::Map<ComponentId, gp::Vector<Entity>> m_removalLogs;   //<! Entities that lost a tracked component.
    ChangeVersion m_version{ 1u };
};

}   // namespace gp::ecs
