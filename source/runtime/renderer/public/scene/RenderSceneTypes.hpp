// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/handles/Handle.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "templates/Enums.hpp"

namespace gp::renderer
{

/// @brief Phantom tag of `RenderInstanceHandle`.
struct RenderInstanceTag
{};

/// @brief Phantom tag of `LightHandle`.
struct LightTag
{};

/// @brief Generational handle of one instance in a `RenderScene`; stable while the instance moves in the dense arrays.
using RenderInstanceHandle = gp::Handle<RenderInstanceTag>;

/// @brief Generational handle of one light in a `RenderScene`.
using LightHandle = gp::Handle<LightTag>;

/// @brief Per-instance flags.
enum class RenderInstanceFlags : UInt32
{
    None = 0u,
    CastShadows = 1u << 0u,   //<! Drawn into shadow maps.
    Dynamic = 1u << 1u,       //<! Dynamic shadow caster (invalidates dynamic VSM slice, preserves static cache).
    Skinned = 1u << 2u        //<! Deforms with its bone palette (`RenderScene::setInstanceBones`).
};

/// @brief Everything needed to add one instance of a mesh to a `RenderScene`.
struct RenderInstanceDesc
{
    /// @brief Mesh drawn.
    MeshHandle mesh{};

    /// @brief One material per mesh section, in section order; copied by `addInstance`.
    gp::ConstVectorView<MaterialHandle> materials{};

    /// @brief Object-to-world transform (row-major, translation in column 3).
    math::Matrix3x4F worldFromLocal{ math::Matrix3x4F::identity() };

    /// @brief Flags.
    RenderInstanceFlags flags{ RenderInstanceFlags::CastShadows };
};

/// @brief Hot per-instance data besides transforms: what to draw it with (16 bytes).
struct RenderInstanceData
{
    MeshHandle mesh{};                                        //<! Mesh drawn.
    UInt32 materialOffset{ 0u };                              //<! First entry in `RenderScene::getMaterialSlots()`.
    RenderInstanceFlags flags{ RenderInstanceFlags::None };   //<! Flags.
};

/// @brief A run `[first, first + count)` of dense instance indices.
struct RenderSceneRange
{
    UInt32 first{ 0u };   //<! First dense index.
    UInt32 count{ 0u };   //<! Number of indices.
};

static_assert(sizeof(RenderInstanceData) == 16, "RenderInstanceData must be one float4.");

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::RenderInstanceFlags);
