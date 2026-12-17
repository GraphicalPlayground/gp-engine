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
    , m_movedMeshes(
          world.query<ecs::With<const RenderInstanceLink, const StaticMeshComponent>, ecs::Changed<WorldTransform>>()
      )
    , m_newLights(world.query<ecs::With<const LightComponent, const WorldTransform>, ecs::Without<RenderLightLink>>())
    , m_changedLights(world.query<
                      ecs::With<const RenderLightLink, const LightComponent, const WorldTransform>,
                      ecs::Changed<LightComponent, WorldTransform>>())
    , m_skinnedMeshes(
          world.query<ecs::With<const RenderInstanceLink, const SkinnedMeshComponent, const WorldTransform>>()
      )
{
    world.trackRemovals<StaticMeshComponent>();
    world.trackRemovals<LightComponent>();
}

void RenderSyncSystem::setJobSystem(gp::thread::JobSystem* const jobSystem) noexcept
{
    m_jobSystem = jobSystem;
}

void RenderSyncSystem::update() noexcept
{
    removeDeadEntities();

    // Extraction: workers read chunks and fill their own staging; the render scene is only touched in the merge.
    m_staging.resize(ecs::Query::getWorkerSlotCount(m_jobSystem));
    m_movedMeshes.forEachChunkParallel(
        m_jobSystem,
        m_lastSeenVersion,
        [this](ecs::ChunkView& chunk, const UInt32 workerIndex) -> void
    {
        const gp::ConstVectorView<RenderInstanceLink> links = chunk.read<RenderInstanceLink>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        WorkerStaging& staging = m_staging[workerIndex];
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            staging.handles.pushBack(links[row].handle);
            staging.transforms.pushBack(worlds[row].worldFromLocal);
        }
    }
    );
    m_changedLights.forEachChunkParallel(
        m_jobSystem,
        m_lastSeenVersion,
        [this](ecs::ChunkView& chunk, const UInt32 workerIndex) -> void
    {
        const gp::ConstVectorView<RenderLightLink> links = chunk.read<RenderLightLink>();
        const gp::ConstVectorView<LightComponent> lights = chunk.read<LightComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        WorkerStaging& staging = m_staging[workerIndex];
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            staging.lights.pushBack(LightUpdate{ links[row].handle, makeGpuLight(lights[row], worlds[row]) });
        }
    }
    );
    for (WorkerStaging& staging: m_staging)
    {
        if (!staging.handles.isEmpty())
        {
            m_renderScene->updateInstanceTransforms(staging.handles.constView(), staging.transforms.constView());
        }
        for (const LightUpdate& update: staging.lights)
        {
            m_renderScene->updateLight(update.handle, update.light);
        }
        staging.handles.clear();
        staging.transforms.clear();
        staging.lights.clear();
    }

    m_newMeshes.forEachChunk(
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<StaticMeshComponent> meshes = chunk.read<StaticMeshComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        const gp::ConstVectorView<ecs::Entity> entities = chunk.getEntities();
        // A deforming mesh invalidates the dynamic shadow slice every frame it moves.
        const renderer::RenderInstanceFlags skinnedFlags =
            chunk.has<SkinnedMeshComponent>()
                ? (renderer::RenderInstanceFlags::Skinned | renderer::RenderInstanceFlags::Dynamic)
                : renderer::RenderInstanceFlags::None;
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
            desc.flags = meshes[row].flags | skinnedFlags;
            const renderer::RenderInstanceHandle handle = m_renderScene->addInstance(desc);
            // Linked even when invalid (material slots exhausted): retrying every frame would not free slots.
            m_commands.add(0u, entities[row], RenderInstanceLink{ handle });
            if (handle.isValid())
            {
                m_instances.insertOrAssign(entities[row].pack(), handle);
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
                m_lights.insertOrAssign(entities[row].pack(), handle);
            }
        }
    }
    );

    m_world->playback(m_commands);
    updateBonePalettes();
    // The rows the playback moved are stamped with the current version: they were synced above, skip them next time.
    m_lastSeenVersion = m_world->getVersion();
}

void RenderSyncSystem::updateBonePalettes() noexcept
{
    // shortcut: every skinned mesh re-poses each frame; track joint `Changed<WorldTransform>` when crowds cost too
    // much.
    m_skinnedMeshes.forEachChunk(
        [this](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<RenderInstanceLink> links = chunk.read<RenderInstanceLink>();
        const gp::ConstVectorView<SkinnedMeshComponent> skins = chunk.read<SkinnedMeshComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            const gp::ConstVectorView<SkinJoint> joints =
                getSkinJoints(skins[row].jointRunOffset, skins[row].jointCount);
            const math::Matrix3x4F localFromWorld = worlds[row].worldFromLocal.inversed();
            m_bones.clear();
            for (const SkinJoint& joint: joints)
            {
                // A dead joint holds its bind pose.
                const WorldTransform* const jointWorld = m_world->get<WorldTransform>(joint.entity);
                m_bones.pushBack(
                    (jointWorld != nullptr) ? localFromWorld * jointWorld->worldFromLocal * joint.inverseBindMatrix
                                            : math::Matrix3x4F::identity()
                );
            }
            m_renderScene->setInstanceBones(links[row].handle, m_bones.constView());
        }
    }
    );
}

void RenderSyncSystem::removeDeadEntities() noexcept
{
    // O(removals): only entities the world logged are visited, never the whole mirror.
    m_world->consumeRemovals<StaticMeshComponent>(m_removed);
    for (const ecs::Entity entity: m_removed)
    {
        // Keyed by the packed handle: a recycled slot (new generation) never matches the mirrored entity.
        const renderer::RenderInstanceHandle* const handle = m_instances.findPtr(entity.pack());
        if (handle == nullptr)
        {
            continue;   // Never mirrored (spawned and removed between updates), or already handled.
        }
        m_renderScene->removeInstance(*handle);
        m_instances.erase(entity.pack());
        // A live entity keeps its link: drop it so a re-added mesh is mirrored again. Stale handles are ignored.
        m_commands.remove<RenderInstanceLink>(0u, entity);
    }

    m_world->consumeRemovals<LightComponent>(m_removed);
    for (const ecs::Entity entity: m_removed)
    {
        const renderer::LightHandle* const handle = m_lights.findPtr(entity.pack());
        if (handle == nullptr)
        {
            continue;
        }
        m_renderScene->removeLight(*handle);
        m_lights.erase(entity.pack());
        m_commands.remove<RenderLightLink>(0u, entity);
    }
}

}   // namespace gp::engine
