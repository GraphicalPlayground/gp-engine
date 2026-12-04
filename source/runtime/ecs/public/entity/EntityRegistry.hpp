// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/handles/SlotMap.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "storage/Archetype.hpp"

namespace gp::ecs
{

/// @brief Where an entity's components live: its archetype, and the chunk and row inside it.
struct EntityLocation
{
    Archetype* archetype{ nullptr };   //<! Archetype matching the entity's current component set.
    ChunkRow chunkRow;                 //<! Chunk and row inside `archetype`.
};

/// @brief Maps each `Entity` to its `EntityLocation`.
/// @details `gp::SlotMap` already is the generational table this needs: a slot index plus a generation per entity, a
///          free list of destroyed slots, and an O(1) lookup that returns `nullptr` for a stale handle (its slot was
///          freed, so the generation no longer matches). Its handle type is `gp::Handle<EntityTag>`, which is `Entity`.
/// @note Pointers returned by `get()` are invalidated by the next `emplace()` or `erase()`; never keep them across a
///       structural change.
using EntityRegistry = gp::SlotMap<EntityLocation, EntityTag>;

}   // namespace gp::ecs
