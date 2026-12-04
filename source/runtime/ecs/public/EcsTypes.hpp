// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/handles/Handle.hpp"
#include "CoreMinimal.hpp"

namespace gp::ecs
{

/// @brief Tag type that makes `Entity` a distinct `gp::Handle` instantiation.
struct EntityTag
{};

/// @brief Generational entity identifier: a slot index into the `EntityRegistry` plus a generation counter.
/// @details A destroyed entity bumps its slot generation, so every handle still held to it compares stale instead of
///          silently aliasing the next entity that reuses the slot.
using Entity = gp::Handle<EntityTag>;

/// @brief Dense, per-`ComponentRegistry` index of a registered component type, in `[0, kMaxComponents)`.
/// @details Doubles as the bit index inside a `ComponentSet`. It is assigned at registration time, so the same type
///          can have different ids in two registries; the stable cross-registry identity is the component name hash.
using ComponentId = UInt16;

/// @brief Dense index of an archetype inside its `World`.
using ArchetypeId = UInt32;

/// @brief Monotonic world version stamped on a chunk column whenever it is written.
/// @details A consumer remembers the last version it processed and skips every column whose version is not newer.
using ChangeVersion = UInt32;

/// @brief Compares change versions in a wrap-safe way.
/// @details A `UInt32` world version incremented ten times per frame at 60 Hz wraps after about 83 days, which a
///          dedicated server reaches. Comparing the signed difference stays correct across the wrap as long as the two
///          versions are less than 2^31 apart. Version 0 means "never": a `reference` of 0 accepts every version.
/// @param[in] version Version being tested (usually a column version).
/// @param[in] reference Version it is compared against (usually the consumer's last seen version).
/// @return True if `version` is more recent than `reference`.
[[nodiscard]] constexpr bool isVersionNewer(const ChangeVersion version, const ChangeVersion reference) noexcept
{
    return reference == 0u || (version != 0u && static_cast<Int32>(version - reference) > 0);
}

/// @brief Maximum number of distinct component types per registry; the width of a `ComponentSet`.
inline constexpr UInt32 kMaxComponents = 256u;

/// @brief Sentinel for "no component" (unregistered type or exhausted registry).
inline constexpr ComponentId kInvalidComponentId = 0xFFFFu;

/// @brief Sentinel for "no archetype".
inline constexpr ArchetypeId kInvalidArchetypeId = 0xFFFFFFFFu;

/// @brief Alignment of every component column inside a chunk (one cache line).
/// @details Also the largest component alignment `GP_ECS_COMPONENT` accepts.
inline constexpr UInt32 kComponentColumnAlignment = 64u;

/// @brief Size of one chunk: header plus every column, sized to stay resident in a core's L1 data cache.
inline constexpr UInt32 kChunkSizeBytes = 16u * 1024u;

/// @brief Maximum number of components in one archetype; bounds the per-column version array in the chunk header.
inline constexpr UInt32 kMaxComponentsPerArchetype = 32u;

}   // namespace gp::ecs
