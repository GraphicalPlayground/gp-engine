// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "CoreMinimal.hpp"                // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "EngineForward.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "query/Query.hpp"
#include "scene/GpuLight.hpp"
#include "scene/RenderSceneTypes.hpp"
#include "threading/jobs/JobSystemForward.hpp"
#include "world/EntityCommandBuffer.hpp"

namespace gp::renderer
{
class RenderScene;
}   // namespace gp::renderer

namespace gp::ecs
{
class World;
}   // namespace gp::ecs

namespace gp::engine
{

/// @brief Mirrors mesh and light entities into a `renderer::RenderScene`: the only ECS-to-renderer path.
/// @details Each update, in order:
///          1. The world's removal log (`consumeRemovals`) for `StaticMeshComponent` / `LightComponent` →
///             `removeInstance` / `removeLight`. It covers destroyed entities and a component removed from a live
///             entity; the latter also loses its link component so a re-added component is mirrored again.
///          2. `Changed<WorldTransform>` with a `RenderInstanceLink` → extracted in parallel
///             (`forEachChunkParallel`) into worker-indexed staging, then one `updateInstanceTransforms` per worker.
///          3. `Changed<LightComponent or WorldTransform>` with a `RenderLightLink` → `GpuLight`s built in parallel,
///             merged with `updateLight`.
///          4. New `StaticMeshComponent` / `LightComponent` entities → `addInstance` / `addLight`; the link component
///             is added through a command buffer, played back at the end. A `SkinnedMeshComponent` adds the
///             `Skinned | Dynamic` instance flags.
///          5. Every linked `SkinnedMeshComponent` → its bone palette from the joints' world transforms
///             (`setInstanceBones`), so a mesh spawned this update is posed before its first frame.
///          Run after `TransformSystem` and before the frame's render graph is built.
/// @note `renderer::RenderScene` is single-writer: workers only fill their own staging; every scene call happens on
///       the thread that runs `update()`.
class GP_ENGINE_API RenderSyncSystem final
{
public:
    /// @brief Builds the system's cached queries and starts the world's removal logs it drains.
    /// @param[in,out] world World to read; must outlive the system.
    /// @param[in,out] renderScene Scene to write; must outlive the system.
    RenderSyncSystem(ecs::World& world, renderer::RenderScene& renderScene) noexcept;

    /// @brief Gives the extraction passes a job system.
    /// @param[in] jobSystem Running job system, or `nullptr` to run on the calling thread.
    void setJobSystem(gp::thread::JobSystem* const jobSystem) noexcept;

    /// @brief Applies every change since the last update to the render scene.
    void update() noexcept;

private:
    /// @brief One changed light, extracted by a worker.
    struct LightUpdate
    {
        renderer::LightHandle handle{};
        renderer::GpuLight light{};
    };

    /// @brief One worker's extraction output, padded to its own cache line so workers never share one.
    struct alignas(64) WorkerStaging
    {
        gp::Vector<renderer::RenderInstanceHandle> handles;   //<! Moved instances.
        gp::Vector<math::Matrix3x4F> transforms;              //<! Their new world transforms.
        gp::Vector<LightUpdate> lights;                       //<! Changed lights.
    };

    /// @brief Builds the bone palette of every linked skinned mesh and hands it to the render scene.
    void updateBonePalettes() noexcept;

    /// @brief Drains the world's removal logs and removes the matching render objects.
    void removeDeadEntities() noexcept;

private:
    ecs::World* m_world{ nullptr };
    renderer::RenderScene* m_renderScene{ nullptr };
    gp::thread::JobSystem* m_jobSystem{ nullptr };
    ecs::Query m_newMeshes;       //<! Meshes without an instance yet.
    ecs::Query m_movedMeshes;     //<! Meshes whose world transform changed.
    ecs::Query m_newLights;       //<! Lights without a render light yet.
    ecs::Query m_changedLights;   //<! Lights whose parameters or transform changed.
    ecs::Query m_skinnedMeshes;   //<! Linked skinned meshes, re-posed every update.
    ecs::EntityCommandBuffer m_commands{};
    /// @brief Mirrored meshes, keyed by `Entity::pack()` (index + generation) so a recycled slot never matches.
    gp::Map<UInt64, renderer::RenderInstanceHandle> m_instances;
    gp::Map<UInt64, renderer::LightHandle> m_lights;   //<! Mirrored lights, keyed like `m_instances`.
    gp::Vector<WorkerStaging> m_staging;               //<! Indexed by worker slot.
    gp::Vector<ecs::Entity> m_removed;                 //<! Removal-log scratch.
    gp::Vector<math::Matrix3x4F> m_bones;              //<! Bone palette scratch.
    ecs::ChangeVersion m_lastSeenVersion{ 0u };
};

}   // namespace gp::engine
