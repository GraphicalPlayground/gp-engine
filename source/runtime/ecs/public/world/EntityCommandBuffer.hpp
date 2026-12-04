// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "EcsTypes.hpp"
#include "memory/HardwareConstants.hpp"

namespace gp::ecs
{

/// @brief Kind of a recorded structural change.
enum class EntityCommandType : UInt8
{
    Create,
    Destroy,
    Add,
    Remove
};

/// @brief One recorded structural change; component values live in the recording slot's payload bytes.
struct EntityCommand
{
    UInt32 sortKey{ 0u };          //<! Playback order key (see `EntityCommandBuffer`).
    EntityCommandType type{ EntityCommandType::Create };
    Entity entity;                 //<! Target, or the placeholder a `Create` defines.
    ComponentTypeInfo component;   //<! Component of `Add`/`Remove`, resolved by name hash at playback.
    UInt32 payloadOffset{ 0u };    //<! Byte offset of the `Add` value in the slot payload.
};

/// @brief Records structural changes (create, destroy, add, remove) from jobs, for `World::playback` at a sync point.
/// @details Recording is lock-free: each thread writes to the stream of its job-system worker slot
///          (`JobSystem::getCurrentWorkerIndex()`, `0` for the main thread), and slots are padded to a cache line so
///          two workers never share one. Nothing in the `World` is touched while recording; component types are stored
///          as their compile-time `ComponentTypeInfo` and resolved at playback.
///          Playback is deterministic whatever the scheduling: the commands of all slots are stable-sorted by
///          `sortKey`. Pass the index of the element being processed (entity row, `ParallelFor` index, ...) so each
///          key is recorded by exactly one job, and commands sharing a key keep their recording order.
///          `create()` returns a placeholder entity (generation 0, never a live handle) that later commands of the same
///          buffer may target; playback swaps it for the real entity.
/// @note A slot must be used by one thread at a time; do not yield between recording calls on a fiber. Commands on
///       an entity that is dead at playback are dropped.
class GP_ECS_API EntityCommandBuffer final
{
    friend class World;

public:
    /// @brief Builds a buffer with one recording stream per possible worker slot (`kMaxJobSystemWorkerSlots`).
    /// @details Sizing for the maximum instead of the live job system means no slot index can ever fall outside the
    ///          buffer, even in release builds where asserts are compiled out. Empty streams own no heap memory.
    EntityCommandBuffer() noexcept;

    /// @brief Records the creation of an empty entity.
    /// @param[in] sortKey Playback order key.
    /// @return Placeholder usable as the target of later commands in this buffer.
    [[nodiscard]] Entity create(const UInt32 sortKey) noexcept;

    /// @brief Records the destruction of an entity.
    /// @param[in] sortKey Playback order key.
    /// @param[in] entity Live entity or placeholder from this buffer.
    void destroy(const UInt32 sortKey, const Entity entity) noexcept;

    /// @brief Records adding (or overwriting) a component.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] sortKey Playback order key.
    /// @param[in] entity Live entity or placeholder from this buffer.
    /// @param[in] value Value copied into the buffer now and into the world at playback.
    template <IsComponent T>
    void add(const UInt32 sortKey, const Entity entity, const T& value = T{}) noexcept
    {
        recordAdd(sortKey, entity, kComponentTypeInfo<T>, &value);
    }

    /// @brief Records removing a component.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @param[in] sortKey Playback order key.
    /// @param[in] entity Live entity or placeholder from this buffer.
    template <IsComponent T>
    void remove(const UInt32 sortKey, const Entity entity) noexcept
    {
        recordCommand(EntityCommand{ sortKey, EntityCommandType::Remove, entity, kComponentTypeInfo<T>, 0u });
    }

    /// @brief Returns the number of recorded commands across all slots.
    /// @return Command count; not synchronized with recording threads.
    [[nodiscard]] UInt32 getCommandCount() const noexcept;

    /// @brief Drops every recorded command; `World::playback` does it after applying them.
    void clear() noexcept;

private:
    /// @brief Commands and payload bytes recorded by one worker slot.
    struct alignas(gp::memory::HardwareConstants::cacheLineSize) Stream
    {
        gp::Vector<EntityCommand> commands;
        gp::Vector<UInt8> payload;
        UInt32 createdCount{ 0u };
    };

    /// @brief Returns the stream of the calling thread's worker slot.
    [[nodiscard]] Stream& getStream() noexcept;

    void recordCommand(const EntityCommand& command) noexcept;
    void recordAdd(
        const UInt32 sortKey, const Entity entity, const ComponentTypeInfo& component, const void* value
    ) noexcept;

private:
    gp::Vector<Stream> m_streams;
};

}   // namespace gp::ecs
