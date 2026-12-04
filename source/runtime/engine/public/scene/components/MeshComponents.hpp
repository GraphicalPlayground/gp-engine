// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "resources/RenderResourceHandles.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::engine
{

/// @brief A mesh drawn at the entity's `WorldTransform`.
/// @note shortcut: one material (section 0), as `GpuScene` draws only section 0; make it a material range when
///       multi-section meshes are drawn.
struct StaticMeshComponent
{
    renderer::MeshHandle mesh{};                                                         //<! Mesh drawn.
    renderer::MaterialHandle material{};                                                 //<! Material of section 0.
    renderer::RenderInstanceFlags flags{ renderer::RenderInstanceFlags::CastShadows };   //<! Instance flags.
};

GP_ECS_COMPONENT(StaticMeshComponent);

/// @brief The `RenderScene` instance created for an entity; added by `RenderSyncSystem`, never by gameplay code.
struct RenderInstanceLink
{
    renderer::RenderInstanceHandle handle{};   //<! Instance in the render scene.
};

GP_ECS_COMPONENT(RenderInstanceLink);

}   // namespace gp::engine
