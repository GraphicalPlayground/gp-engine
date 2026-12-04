// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Memory.hpp"               // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "EcsTypes.hpp"                      // IWYU pragma: keep
#include "hashing/StringHash.hpp"
#include <concepts>

namespace gp::ecs
{

/// @brief Compile-time description of a component type: everything the ECS needs to store it, without RTTI.
struct ComponentTypeInfo
{
    gp::StringView name;      //<! Name as written in `GP_ECS_COMPONENT(...)`.
    UInt64 nameHash{ 0u };    //<! FNV-1a 64 of `name`; the identity of the type across registries and DLLs.
    UInt32 size{ 0u };        //<! `sizeof` of the type, in bytes.
    UInt32 alignment{ 0u };   //<! `alignof` of the type, in bytes; at most `kComponentColumnAlignment`.

public:
    /// @brief Builds the description of a component from its name, size and alignment.
    /// @param[in] typeName Null-terminated name of the type.
    /// @param[in] typeSize `sizeof` of the type.
    /// @param[in] typeAlignment `alignof` of the type.
    /// @return The filled description.
    [[nodiscard]] static constexpr ComponentTypeInfo
        make(const char* const typeName, const UInt32 typeSize, const UInt32 typeAlignment) noexcept
    {
        return ComponentTypeInfo{
            gp::StringView(typeName),
            gp::hashing::BasicStringHash<>(typeName).value(),
            typeSize,
            typeAlignment,
        };
    }
};

/// @brief A type registered with `GP_ECS_COMPONENT`.
/// @details The macro defines a `gpEcsDescribeComponent(const T*)` overload next to the type, which this concept finds
///          through argument-dependent lookup. That is why the macro works in any namespace without reopening
///          `gp::ecs`.
template <typename T>
concept IsComponent = requires {
    {
        gpEcsDescribeComponent(static_cast<const T*>(nullptr))
    } -> std::same_as<ComponentTypeInfo>;
};

/// @brief Compile-time description of the component type `T`.
template <IsComponent T>
inline constexpr ComponentTypeInfo kComponentTypeInfo = gpEcsDescribeComponent(static_cast<const T*>(nullptr));

}   // namespace gp::ecs

/// @brief Registers `InType` as an ECS component.
/// @details Place it right after the type, in the same namespace. It rejects at compile time any type that is not
///          trivially copyable (chunks move rows with `memcpy` and never run constructors or destructors) or that is
///          aligned beyond a chunk column. The id is the FNV-1a hash of the spelled name, so two components must not
///          share a spelling: register namespaced duplicates with their qualified name.
/// @param InType The component type.
#define GP_ECS_COMPONENT(InType)                                                                                    \
    [[maybe_unused]] consteval ::gp::ecs::ComponentTypeInfo gpEcsDescribeComponent(const InType*) noexcept         \
    {                                                                                                               \
        return ::gp::ecs::ComponentTypeInfo::make(                                                                  \
            #InType, static_cast<::gp::UInt32>(sizeof(InType)), static_cast<::gp::UInt32>(alignof(InType))          \
        );                                                                                                          \
    }                                                                                                               \
    static_assert(                                                                                                  \
        ::gp::concepts::IsTriviallyCopyable<InType>, "GP_ECS_COMPONENT: " #InType " must be trivially copyable."    \
    );                                                                                                              \
    static_assert(                                                                                                  \
        alignof(InType) <= ::gp::ecs::kComponentColumnAlignment,                                                    \
        "GP_ECS_COMPONENT: " #InType " is aligned beyond a chunk column (64 bytes)."                                \
    )
