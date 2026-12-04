// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "containers/arrays/Array.hpp"
#include "containers/maps/Map.hpp"
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "EcsTypes.hpp"

namespace gp::ecs
{

/// @brief Per-world table that turns component types into dense `ComponentId`s and stores their size and alignment.
/// @details Ids are handed out in registration order, `0, 1, 2, ...`, so they index the metadata table directly and
///          double as `ComponentSet` bit indices. Lookups by type go through the compile-time name hash, never through
///          a per-type static, so a component registered from one DLL is found from another.
/// @note Not thread-safe for registration. Register every component during world setup; concurrent lookups after that
///       are read-only and safe.
class GP_ECS_API ComponentRegistry final
{
public:
    /// @brief Registers the component type `T`, or returns its id if it is already registered.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @return The id of `T`, or `kInvalidComponentId` once `kMaxComponents` types are registered.
    template <IsComponent T>
    ComponentId registerComponent() noexcept
    {
        return registerComponent(kComponentTypeInfo<T>);
    }

    /// @brief Registers a component from its description, or returns its id if its name hash is already registered.
    /// @param[in] info Component description; `size` and `alignment` must be non-zero.
    /// @return The id of the component, or `kInvalidComponentId` once `kMaxComponents` types are registered.
    /// @note Asserts if the name hash is already registered with a different size or alignment, which means two
    ///       different types share a spelling.
    ComponentId registerComponent(const ComponentTypeInfo& info) noexcept;

    /// @brief Looks up the id of the component type `T`.
    /// @tparam T Type registered with `GP_ECS_COMPONENT`.
    /// @return The id of `T`, or `kInvalidComponentId` if it is not registered here.
    template <IsComponent T>
    [[nodiscard]] ComponentId find() const noexcept
    {
        return find(kComponentTypeInfo<T>.nameHash);
    }

    /// @brief Looks up a component id by name hash.
    /// @param[in] nameHash `ComponentTypeInfo::nameHash` of the component.
    /// @return The id, or `kInvalidComponentId` if no registered component has this hash.
    [[nodiscard]] ComponentId find(const UInt64 nameHash) const noexcept;

    /// @brief Returns the description of a registered component.
    /// @param[in] id A registered id (`id < getCount()`).
    /// @return The description stored at registration.
    [[nodiscard]] const ComponentTypeInfo& getInfo(const ComponentId id) const noexcept;

    /// @brief Returns the number of registered components.
    /// @return Count in `[0, kMaxComponents]`; also the next id to be handed out.
    [[nodiscard]] UInt32 getCount() const noexcept;

private:
    gp::Array<ComponentTypeInfo, kMaxComponents> m_infos;   //<! Indexed by `ComponentId`.
    gp::Map<UInt64, ComponentId> m_idsByNameHash;           //<! Name hash -> id.
    UInt32 m_count{ 0u };
};

}   // namespace gp::ecs
