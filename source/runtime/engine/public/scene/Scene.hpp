// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "EngineForward.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "scene/systems/CameraSystem.hpp"
#include "scene/systems/RenderSyncSystem.hpp"
#include "scene/systems/TransformSystem.hpp"
#include "threading/jobs/JobSystemForward.hpp"
#include "world/World.hpp"

namespace gp::renderer
{
class GpuResourceManager;
class RenderScene;
struct RenderView;
}   // namespace gp::renderer

namespace gp::engine
{

/// @brief A game world bound to a render scene: entities, components, and the systems that run on them.
/// @details `update()` runs, in order: `TransformSystem` → `RenderSyncSystem` → `CameraSystem`, then advances the
///          world version so that writes made after it (next frame's gameplay) count as new changes.
/// @note Not thread-safe: gameplay writes and `update()` happen on the thread that owns the scene.
class GP_ENGINE_API Scene final
{
public:
    /// @brief Builds an empty world mirrored into `renderScene`.
    /// @param[in,out] renderScene Render scene the meshes and lights go to; must outlive the scene.
    explicit Scene(renderer::RenderScene& renderScene) noexcept;

    /// @brief Copying and moving are disabled: systems hold the world's address.
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;

    /// @brief Gives access to the entities and components.
    /// @return The world.
    [[nodiscard]] ecs::World& getWorld() noexcept
    {
        return m_world;
    }

    /// @brief Gives the systems a job system for their parallel chunk passes.
    /// @param[in] jobSystem Running job system, or `nullptr` to run every pass on the calling thread.
    void setJobSystem(gp::thread::JobSystem* const jobSystem) noexcept;

    /// @brief Runs the frame's systems and fills the camera fields of `outView`.
    /// @param[in] aspectRatio Viewport width over height.
    /// @param[in,out] outView View whose camera fields are written (kept when the world has no camera).
    void update(const Float32 aspectRatio, renderer::RenderView& outView) noexcept;

    /// @brief Computes the world-space box around every mesh entity (from the meshes' object-space bounds).
    /// @param[in] resources Manager the mesh handles resolve through.
    /// @return The box; empty (`isEmpty()`) when the scene has no mesh.
    [[nodiscard]] math::Aabb computeMeshBounds(const renderer::GpuResourceManager& resources) noexcept;

private:
    ecs::World m_world{};
    TransformSystem m_transforms;
    RenderSyncSystem m_renderSync;
    CameraSystem m_cameras;
};

}   // namespace gp::engine
