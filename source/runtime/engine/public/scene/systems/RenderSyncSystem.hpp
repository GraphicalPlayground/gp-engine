// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "EngineForward.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "query/Query.hpp"
#include "scene/RenderSceneTypes.hpp"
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
///          1. Tracked entities that died → `removeInstance` / `removeLight`.
///          2. `Changed<WorldTransform>` with a `RenderInstanceLink` → one `updateInstanceTransforms` per chunk.
///          3. `Changed<LightComponent or WorldTransform>` with a `RenderLightLink` → `updateLight`.
///          4. New `StaticMeshComponent` / `LightComponent` entities → `addInstance` / `addLight`; the link component
///             is added through a command buffer, played back at the end.
///          Run after `TransformSystem` and before the frame's render graph is built.
class GP_ENGINE_API RenderSyncSystem final
{
public:
    /// @brief Builds the system's cached queries.
    /// @param[in,out] world World to read; must outlive the system.
    /// @param[in,out] renderScene Scene to write; must outlive the system.
    RenderSyncSystem(ecs::World& world, renderer::RenderScene& renderScene) noexcept;

    /// @brief Applies every change since the last update to the render scene.
    void update() noexcept;

private:
    /// @brief An entity mirrored by the render scene, kept to notice its destruction.
    template <typename InHandle>
    struct Tracked
    {
        ecs::Entity entity{};   //<! Source entity.
        InHandle handle{};      //<! Its render-scene object.
    };

    /// @brief Removes the render objects of tracked entities that are no longer alive.
    void removeDeadEntities() noexcept;

private:
    ecs::World* m_world{ nullptr };
    renderer::RenderScene* m_renderScene{ nullptr };
    ecs::Query m_newMeshes;       //<! Meshes without an instance yet.
    ecs::Query m_movedMeshes;     //<! Meshes whose world transform changed.
    ecs::Query m_newLights;       //<! Lights without a render light yet.
    ecs::Query m_changedLights;   //<! Lights whose parameters or transform changed.
    ecs::EntityCommandBuffer m_commands{};
    gp::Vector<Tracked<renderer::RenderInstanceHandle>> m_instances;   //<! Every mirrored mesh.
    gp::Vector<Tracked<renderer::LightHandle>> m_lights;               //<! Every mirrored light.
    gp::Vector<renderer::RenderInstanceHandle> m_handleScratch;        //<! One chunk's handles.
    gp::Vector<math::Matrix3x4F> m_transformScratch;                   //<! One chunk's transforms.
    ecs::ChangeVersion m_lastSeenVersion{ 0u };
};

}   // namespace gp::engine
