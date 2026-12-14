// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/EntityPicker.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/TransformGizmo.hpp"
#include "templates/NumericLimits.hpp"
#include "world/World.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::editor
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

/// @brief Pick radius around a point light, in world units (its marker cube is `0.14` wide).
constexpr gp::Float32 kLightPickRadius = 0.1f;

/// @brief Intersects a ray with a box using the slab method.
/// @param[in] origin Ray origin, in the box's space.
/// @param[in] direction Ray direction, in the box's space (need not be unit: the returned parameter scales with it).
/// @param[in] box Box.
/// @param[out] outDistance Ray parameter of the entry point (`0` when the origin is inside).
/// @return True when the ray hits the box in front of its origin.
[[nodiscard]] bool intersectBox(
    const Vec3& origin, const Vec3& direction, const gp::math::Aabb& box, gp::Float32& outDistance
) noexcept
{
    gp::Float32 tMin = 0.0f;
    gp::Float32 tMax = gp::NumericLimits<gp::Float32>::max();
    for (gp::Int32 axis = 0; axis < 3; ++axis)
    {
        if (gp::math::abs(direction[axis]) < 1.0e-12f)
        {
            // Parallel to this slab: inside it for the whole ray, or never.
            if (origin[axis] < box.min[axis] || origin[axis] > box.max[axis])
            {
                return false;
            }
            continue;
        }
        const gp::Float32 inverse = 1.0f / direction[axis];
        gp::Float32 tNear = (box.min[axis] - origin[axis]) * inverse;
        gp::Float32 tFar = (box.max[axis] - origin[axis]) * inverse;
        if (tNear > tFar)
        {
            const gp::Float32 swap = tNear;
            tNear = tFar;
            tFar = swap;
        }
        tMin = (tNear > tMin) ? tNear : tMin;
        tMax = (tFar < tMax) ? tFar : tMax;
        if (tMin > tMax)
        {
            return false;
        }
    }
    outDistance = tMin;
    return true;
}

}   // namespace

gp::ecs::Entity pickEntity(
    gp::ecs::World& world,
    const gp::renderer::GpuResourceManager& resources,
    const GizmoView& view,
    const gp::Float32 u,
    const gp::Float32 v
) noexcept
{
    if (!view.isValid())
    {
        return gp::ecs::Entity{};
    }

    const Vec3 origin = view.eye;
    const Vec3 direction = view.getRayDirection(u, v);
    gp::ecs::Entity picked{};
    gp::Float32 nearest = gp::NumericLimits<gp::Float32>::max();

    world.query<gp::ecs::With<const gp::engine::StaticMeshComponent, const gp::engine::WorldTransform>>().forEachChunk(
        [&resources, &origin, &direction, &picked, &nearest](gp::ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<gp::ecs::Entity> entities = chunk.getEntities();
        const gp::ConstVectorView<gp::engine::StaticMeshComponent> meshes =
            chunk.read<gp::engine::StaticMeshComponent>();
        const gp::ConstVectorView<gp::engine::WorldTransform> worlds = chunk.read<gp::engine::WorldTransform>();
        for (gp::UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            if (!meshes[row].mesh.isValid())
            {
                continue;
            }
            const gp::math::Aabb bounds = resources.getMesh(meshes[row].mesh).layout.bounds.toAabb();
            if (bounds.isEmpty())
            {
                continue;
            }
            // In local space the box is axis-aligned; the unnormalized direction keeps the world ray parameter.
            const gp::math::Matrix3x4F localFromWorld = worlds[row].worldFromLocal.inversed();
            gp::Float32 distance = 0.0f;
            if (intersectBox(
                    localFromWorld.transformPoint(origin),
                    localFromWorld.transformDirection(direction),
                    bounds,
                    distance
                ) &&
                distance < nearest)
            {
                nearest = distance;
                picked = entities[row];
            }
        }
    }
    );

    world.query<gp::ecs::With<const gp::engine::LightComponent, const gp::engine::WorldTransform>>().forEachChunk(
        [&origin, &direction, &picked, &nearest](gp::ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<gp::ecs::Entity> entities = chunk.getEntities();
        const gp::ConstVectorView<gp::engine::LightComponent> lights = chunk.read<gp::engine::LightComponent>();
        const gp::ConstVectorView<gp::engine::WorldTransform> worlds = chunk.read<gp::engine::WorldTransform>();
        for (gp::UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            // Only point lights have a marker to click; a directional light has no position.
            if (lights[row].type != gp::renderer::GpuLightType::Point)
            {
                continue;
            }
            const Vec3 toCenter = worlds[row].worldFromLocal.getTranslation() - origin;
            const gp::Float32 along = Vec3::dot(toCenter, direction);
            const gp::Float32 missSquared = toCenter.lengthSquared() - along * along;
            const gp::Float32 radiusSquared = kLightPickRadius * kLightPickRadius;
            if (along <= 0.0f || missSquared > radiusSquared)
            {
                continue;
            }
            const gp::Float32 distance = along - gp::math::sqrt(radiusSquared - missSquared);
            if (distance < nearest)
            {
                nearest = distance;
                picked = entities[row];
            }
        }
    }
    );
    return picked;
}

}   // namespace gp::editor
