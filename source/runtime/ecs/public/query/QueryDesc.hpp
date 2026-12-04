// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"   // IWYU pragma: keep
#include "component/ComponentRegistry.hpp"
#include "component/ComponentSet.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include <type_traits>

namespace gp::ecs
{

/// @brief Resolved query filter: three component masks, matched against archetype signatures and chunk versions.
struct QueryDesc
{
    ComponentSet with;            //<! Every component an archetype must have.
    ComponentSet without;         //<! Components an archetype must not have.
    ComponentSet changed;         //<! Chunk passes if any of these columns was written after the caller's last version.
    bool isSatisfiable{ true };   //<! False if a component could not be registered; the query then matches nothing.

public:
    /// @brief Tests an archetype signature against `with` and `without`.
    /// @param[in] signature Archetype signature.
    /// @return True if the archetype's chunks belong to the query.
    [[nodiscard]] bool matches(const ComponentSet& signature) const noexcept
    {
        return isSatisfiable && signature.containsAll(with) && !signature.intersects(without);
    }

    /// @brief Adds the component `T` to one of the masks, registering it if needed.
    /// @tparam T Component type; `const` is ignored.
    /// @param[in,out] registry Registry that resolves `T`.
    /// @param[in,out] mask Mask of this descriptor receiving the bit.
    template <typename T>
    void addComponent(ComponentRegistry& registry, ComponentSet& mask) noexcept
    {
        const ComponentId id = registry.registerComponent<std::remove_const_t<T>>();
        if (id == kInvalidComponentId)
        {
            isSatisfiable = false;
            return;
        }
        mask.set(id);
    }
};

/// @brief Query filter: archetypes must have every listed component. `const` documents read-only intent.
/// @tparam InComponents Component types.
template <typename... InComponents>
struct With
{
    /// @brief Adds the components to `desc.with`.
    /// @param[in,out] registry Registry resolving the components.
    /// @param[in,out] desc Descriptor being built.
    static void appendTo(ComponentRegistry& registry, QueryDesc& desc) noexcept
    {
        (desc.addComponent<InComponents>(registry, desc.with), ...);
    }
};

/// @brief Query filter: archetypes must have none of the listed components.
/// @tparam InComponents Component types.
template <typename... InComponents>
struct Without
{
    /// @brief Adds the components to `desc.without`.
    /// @param[in,out] registry Registry resolving the components.
    /// @param[in,out] desc Descriptor being built.
    static void appendTo(ComponentRegistry& registry, QueryDesc& desc) noexcept
    {
        (desc.addComponent<InComponents>(registry, desc.without), ...);
    }
};

/// @brief Query filter: archetypes must have the listed components (implies `With`), and a chunk is visited only if
///        at least one of their columns was written after the version passed to `Query::forEachChunk`.
/// @tparam InComponents Component types.
template <typename... InComponents>
struct Changed
{
    /// @brief Adds the components to `desc.with` and `desc.changed`.
    /// @param[in,out] registry Registry resolving the components.
    /// @param[in,out] desc Descriptor being built.
    static void appendTo(ComponentRegistry& registry, QueryDesc& desc) noexcept
    {
        (desc.addComponent<InComponents>(registry, desc.with), ...);
        (desc.addComponent<InComponents>(registry, desc.changed), ...);
    }
};

}   // namespace gp::ecs
