// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "assets/RenderAssetBridge.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "EngineForward.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"
#include "scene/Scene.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::rdg
{
class RDGBuilder;
class RDGHost;
}   // namespace gp::rdg

namespace gp::engine
{

/// @brief The runtime shared by the editor and the standalone game: one scene, its render mirror and the renderer.
/// @details Owns the `Scene` (game world), the `renderer::RenderScene` it syncs into, the GPU resources, and the
///          `DeferredRenderer`. `initialize()` registers two render-graph features, in this order:
///          1. `EngineSceneInputs` publishes `renderer::RenderFrameInputs` (scene, resources, view).
///          2. `DeferredRenderer` consumes them.
///          An application registering its own features before `initialize()` runs them before both.
/// @note The scene's chunk passes run on the `JobSystem` given to `initialize()`; without one they run on the calling
///       thread.
class GP_ENGINE_API Engine final
{
public:
    /// @brief Builds an engine with an empty scene and no render resources.
    Engine() noexcept;

    /// @brief Copying and moving are disabled: the scene and the render graph hold addresses inside.
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;

    /// @brief Creates the GPU resources and registers the render-graph features when rendering is possible.
    /// @param[in,out] host Render-graph host; nothing is registered when it is not initialized.
    /// @param[in] shaders Deferred pipeline shaders, or `nullptr` to run without rendering (no GPU resources, no
    ///            render features: the scene still updates).
    /// @param[in] jobSystem Optional `JobSystem`: the scene systems' parallel chunk passes and `RenderAssetBridge`'s
    ///            background zstd decode run on it. Set even when rendering is off.
    void initialize(
        rdg::RDGHost& host, const renderer::DeferredRendererShaders* shaders, gp::thread::JobSystem* jobSystem = nullptr
    ) noexcept;

    /// @brief Unregisters the features and releases the GPU resources.
    /// @param[in,out] host Host given to `initialize()`.
    /// @note Call with the GPU idle: the resources are destroyed now.
    void shutdown(rdg::RDGHost& host) noexcept;

    /// @brief Runs the scene's systems and builds this frame's view; call once per frame before the graph is built.
    /// @param[in] deltaSeconds Frame time, stored in the view.
    void update(const Float32 deltaSeconds) noexcept;

    /// @brief Gives access to the game world.
    /// @return The scene.
    [[nodiscard]] Scene& getScene() noexcept
    {
        return m_scene;
    }

    /// @brief Gives access to the render mirror (read it; `RenderSyncSystem` owns the writes).
    /// @return The render scene.
    [[nodiscard]] renderer::RenderScene& getRenderScene() noexcept
    {
        return m_renderScene;
    }

    /// @brief Gives access to the GPU resources meshes, textures and materials are created in.
    /// @return The manager, or `nullptr` when rendering is off.
    [[nodiscard]] renderer::GpuResourceManager* getResources() noexcept
    {
        return m_resources.get();
    }

    /// @brief Cooked asset loader uploading into `getResources()`.
    /// @return The bridge, or null before `initialize` succeeds (no GPU).
    [[nodiscard]] RenderAssetBridge* getAssets() noexcept
    {
        return m_assets.get();
    }

    /// @brief Gives access to the view built by `update()`; fields the camera does not own can be set after it.
    /// @return The view published this frame.
    [[nodiscard]] renderer::RenderView& getView() noexcept
    {
        return m_view;
    }

    /// @brief Gives access to the deferred renderer (its settings: render size, debug toggles).
    /// @return The renderer.
    [[nodiscard]] renderer::DeferredRenderer& getDeferredRenderer() noexcept
    {
        return m_deferredRenderer;
    }

private:
    /// @brief `EngineSceneInputs` feature: publishes `RenderFrameInputs` on the blackboard.
    /// @param[in,out] builder Graph being built.
    /// @param[in] backBuffer Unused.
    /// @param[in] userData The `Engine`.
    static void publishFrameInputs(rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

private:
    renderer::RenderScene m_renderScene{};
    Scene m_scene;
    gp::UniquePtr<renderer::GpuResourceManager> m_resources{};
    gp::UniquePtr<RenderAssetBridge> m_assets{};
    renderer::DeferredRenderer m_deferredRenderer{};
    renderer::RenderView m_view{};
    UInt32 m_frameIndex{ 0u };
    bool m_isRegistered{ false };
};

}   // namespace gp::engine
