// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"

namespace gp::ecs
{

class World;

}   // namespace gp::ecs

namespace gp::renderer
{

class GpuResourceManager;

}   // namespace gp::renderer

namespace gp::editor
{

struct GizmoView;

/// @brief Returns the entity under a viewport position: the nearest static mesh or point light hit by the mouse ray.
/// @details CPU ray cast, no GPU readback: the ray is moved into each mesh's local space (inverse world matrix) and
///          slab-tested against the mesh's cooked bounding box, so the test stays exact under rotation and
///          non-uniform scale. Point lights are spheres around their marker. Picks the box, not the triangles: a
///          click in the empty corner of a mesh's box still selects it.
/// @param[in,out] world World to search (non-const only because ECS queries are).
/// @param[in] resources GPU resource manager holding the mesh bounds.
/// @param[in] view Camera the viewport image was rendered with.
/// @param[in] u Horizontal position, `0` left to `1` right.
/// @param[in] v Vertical position, `0` top to `1` bottom.
/// @return Nearest hit entity, or an invalid one when the ray hits nothing.
[[nodiscard]] gp::ecs::Entity pickEntity(
    gp::ecs::World& world,
    const gp::renderer::GpuResourceManager& resources,
    const GizmoView& view,
    gp::Float32 u,
    gp::Float32 v
) noexcept;

}   // namespace gp::editor
