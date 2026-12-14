// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/systems/RenderSyncSystem.hpp"
#include "maths/base/Arithmetic.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/RenderScene.hpp"
#include "world/World.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::engine
{

namespace
{

/// @brief Builds the renderer light of an entity.
/// @param[in] light Light parameters.
/// @param[in] world Placement: translation is the position, local -Z the direction of travel.
/// @return The GPU light.
[[nodiscard]] renderer::GpuLight makeGpuLight(const LightComponent& light, const WorldTransform& world) noexcept
{
    const math::Matrix3x4F& m = world.worldFromLocal;
    renderer::GpuLight gpuLight{};
    gpuLight.type = light.type;
    gpuLight.range = light.range;
    gpuLight.spotCosInner = light.spotCosInner;
    gpuLight.spotCosOuter = light.spotCosOuter;
    const Float32 position[3]{ m.m03, m.m13, m.m23 };
    const Float32 direction[3]{ -m.m02, -m.m12, -m.m22 };
    // A scaled transform must not scale the direction.
    const Float32 lengthSquared =
        direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2];
    const Float32 inverseLength = (lengthSquared > 0.0f) ? 1.0f / gp::math::sqrt(lengthSquared) : 0.0f;
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        gpuLight.position[axis] = position[axis];
        gpuLight.direction[axis] = direction[axis] * inverseLength;
        gpuLight.color[axis] = light.color[axis] * light.intensity;
    }
    return gpuLight;
}

}   // namespace

RenderSyncSystem::RenderSyncSystem(ecs::World& world, renderer::RenderScene& renderScene) noexcept
    : m_world(&world)
    , m_renderScene(&renderScene)
    , m_newMeshes(
          world.query<ecs::With<const StaticMeshComponent, const WorldTransform>, ecs::Without<RenderInstanceLink>>()
      )
    , m_movedMeshes(world.query<ecs::With<const RenderInstanceLink>, ecs::Changed<WorldTransform>>())
    , m_newLights(world.query<ecs::With<const LightComponent, const WorldTransform>, ecs::Without<RenderLightLink>>())
    , m_changedLights(world.query<
                      ecs::With<const RenderLightLink, const LightComponent, const WorldTransform>,
                      ecs::Changed<LightComponent, WorldTransform>>())
{}

void RenderSyncSystem::update() noexcept
{
    removeDeadEntities();

    m_movedMeshes.forEachChunk(
        m_lastSeenVersion,
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<RenderInstanceLink> links = chunk.read<RenderInstanceLink>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        m_handleScratch.clear();
        m_transformScratch.clear();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            m_handleScratch.pushBack(links[row].handle);
            m_transformScratch.pushBack(worlds[row].worldFromLocal);
        }
        m_renderScene->updateInstanceTransforms(m_handleScratch.constView(), m_transformScratch.constView());
    }
    );

    m_changedLights.forEachChunk(
        m_lastSeenVersion,
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<RenderLightLink> links = chunk.read<RenderLightLink>();
        const gp::ConstVectorView<LightComponent> lights = chunk.read<LightComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            m_renderScene->updateLight(links[row].handle, makeGpuLight(lights[row], worlds[row]));
        }
    }
    );

    m_newMeshes.forEachChunk(
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<StaticMeshComponent> meshes = chunk.read<StaticMeshComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        const gp::ConstVectorView<ecs::Entity> entities = chunk.getEntities();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            renderer::RenderInstanceDesc desc{};
            desc.mesh = meshes[row].mesh;
            if (meshes[row].materialRunCount > 0u)
            {
                desc.materials = getStaticMeshMaterials(meshes[row].materialRunOffset, meshes[row].materialRunCount);
            }
            else if (meshes[row].material.isValid())
            {
                desc.materials = gp::ConstVectorView<renderer::MaterialHandle>(&meshes[row].material, 1u);
            }
            desc.worldFromLocal = worlds[row].worldFromLocal;
            desc.flags = meshes[row].flags;
            const renderer::RenderInstanceHandle handle = m_renderScene->addInstance(desc);
            // Linked even when invalid (material slots exhausted): retrying every frame would not free slots.
            m_commands.add(0u, entities[row], RenderInstanceLink{ handle });
            if (handle.isValid())
            {
                m_instances.pushBack(Tracked<renderer::RenderInstanceHandle>{ entities[row], handle });
            }
        }
    }
    );

    m_newLights.forEachChunk(
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<LightComponent> lights = chunk.read<LightComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        const gp::ConstVectorView<ecs::Entity> entities = chunk.getEntities();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            const renderer::LightHandle handle = m_renderScene->addLight(makeGpuLight(lights[row], worlds[row]));
            m_commands.add(0u, entities[row], RenderLightLink{ handle });
            if (handle.isValid())
            {
                m_lights.pushBack(Tracked<renderer::LightHandle>{ entities[row], handle });
            }
        }
    }
    );

    m_world->playback(m_commands);
    // The rows the playback moved are stamped with the current version: they were synced above, skip them next time.
    m_lastSeenVersion = m_world->getVersion();
}

void RenderSyncSystem::removeDeadEntities() noexcept
{
    // shortcut: a scan of every mirrored entity per update (O(n) liveness checks); switch to destruction events
    //           from the world when scenes reach ~100k render entities.
    for (UInt32 i = 0u; i < m_instances.size();)
    {
        if (m_world->isAlive(m_instances[i].entity))
        {
            ++i;
            continue;
        }
        m_renderScene->removeInstance(m_instances[i].handle);
        m_instances.removeAtSwap(i);
    }
    for (UInt32 i = 0u; i < m_lights.size();)
    {
        if (m_world->isAlive(m_lights[i].entity))
        {
            ++i;
            continue;
        }
        m_renderScene->removeLight(m_lights[i].handle);
        m_lights.removeAtSwap(i);
    }
}

}   // namespace gp::engine
