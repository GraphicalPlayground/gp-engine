// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Application.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "DeferredRenderer.hpp"
#include "scene/EditorOverlayRenderer.hpp"
#include "scene/EditorShaderLibrary.hpp"
#include "scene/RenderScene.hpp"
#include "scene/SandboxScene.hpp"
#include "SceneRenderView.hpp"
#include "ui/EditorUI.hpp"

namespace gp::editor
{

/// @brief Sandbox editor host: wires HAL input, the editor UI and the RDG scene renderers into the frame loop.
/// @details Owns no logic of its own beyond orchestration and input routing:
///          - `EditorUI` builds the ImGui frame and decides which input it captures;
///          - `ViewportCamera` / `SandboxScene` hold the simulated state;
///          - `RenderScene` holds the glTF scene loaded at startup (`-scene=<vfs uri>`, DamagedHelmet by default), or
///            the built-in cube demo when it fails to load;
///          - `EditorShaderLibrary` compiles the engine shaders into the RDG host's registry and hot-reloads them;
///          - `DeferredRenderer` (an RDG feature) renders the scene into the Viewport texture or the backbuffer;
///          - `EditorOverlayRenderer` adds the forward gizmo pass on top, and ImGui is the last RDG pass;
///          - `SandboxDemos` hosts the temporary HAL smoke tests (dialogs, clipboard, gamepad, stdin shell).
class EditorApplication final : public gp::Application
{
public:
    /// @brief Inherit parent constructors.
    using gp::Application::Application;

    /// @copydoc gp::Application::~Application()
    virtual ~EditorApplication() noexcept override = default;

protected:
    /// @copydoc gp::Application::onInitialize()
    /// @note Logs subsystem readiness, compiles the shaders and creates the overlay renderer (fatal on failure) and the
    /// UI
    ///       (non-fatal), then registers the scene-view and deferred features with the RDG host.
    [[nodiscard]] virtual bool onInitialize() noexcept override;

    /// @copydoc gp::Application::onUpdate()
    virtual void onUpdate(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onRender()
    /// @note Sizes the deferred renderer to the scene target and snapshots the frame's draw list and lights, before the
    ///       RDG frame.
    virtual void onRender(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onBuildRDG()
    /// @note Runs after the registered features: adds the gizmo pass and the ImGui overlay pass.
    virtual void onBuildRDG(
        rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, const ApplicationFrameContext& frameContext
    ) noexcept override;

    /// @copydoc gp::Application::onShutdown()
    /// @note Drops the RDG features, pipelines and shaders, then the UI and scene RHI resources, then drains the GPU
    /// and
    ///       flushes the deletion queues.
    virtual void onShutdown() noexcept override;

    /// @copydoc gp::Application::onKeyboardEvent()
    virtual void onKeyboardEvent(const hal::event::KeyboardEvent& ev) noexcept override;

    /// @copydoc gp::Application::onMouseEvent()
    virtual void onMouseEvent(const hal::event::MouseEvent& ev) noexcept override;

    /// @copydoc gp::Application::onTextInputEvent()
    virtual void onTextInputEvent(const hal::event::TextInputEvent& ev, gp::StringView utf8Text) noexcept override;

    /// @copydoc gp::Application::onWindowEvent()
    virtual void onWindowEvent(const hal::event::WindowEvent& ev) noexcept override;

private:
    /// @brief Logs VFS, console, module, RHI, display, job system and command-line state at startup.
    void logStartupReport() noexcept;

    /// @brief Pass-registry callback run before the deferred renderer: publishes `renderer::SceneRenderView` (camera,
    ///        lights, draws) and, when the Viewport texture exists, imports it as `renderer::SceneViewOutput` so the
    ///        scene lands there instead of on the backbuffer.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] backBuffer Imported swapchain backbuffer (unused).
    /// @param[in] userData The `EditorApplication`.
    static void publishSceneView(rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Snapshots the camera, lights and draw list of this frame into `m_sceneView` (animates the cube demo).
    /// @param[in] deltaSeconds Frame delta time in seconds.
    void buildSceneView(gp::Float32 deltaSeconds) noexcept;

    /// @brief Sandbox scene state (camera, animation clock, wireframe).
    SandboxScene m_scene{};

    /// @brief Flat GPU scene: the glTF asset loaded at startup, or the cube demo.
    RenderScene m_renderScene{};

    /// @brief True when `m_renderScene` is the cube demo (instance 0 spins).
    bool m_isDemoScene{ false };

    /// @brief Shader compiler front end and hot-reload bridge of the RDG host.
    EditorShaderLibrary m_shaders{};

    /// @brief Forward gizmo pass, plus the Viewport panel's color target.
    EditorOverlayRenderer m_overlay{};

    /// @brief This frame's view; `draws` / `lights` point into the two arrays below.
    renderer::SceneRenderView m_sceneView{};

    /// @brief This frame's opaque draws, rebuilt in `onRender()` (stable until the frame has executed).
    gp::Vector<renderer::SceneMeshDraw> m_sceneDraws{};

    /// @brief This frame's point lights.
    gp::Vector<renderer::ScenePointLight> m_sceneLights{};

    /// @brief Previous frame's unjittered view-projection matrix (for TAA velocity reprojection).
    gp::math::Matrix4x4F m_prevViewProjection{};

    /// @brief Previous frame's per-instance world transforms (for moving-object motion vectors).
    gp::Vector<gp::math::Matrix4x4F> m_prevWorldTransforms{};

    /// @brief True once at least one frame has populated `m_prevViewProjection`.
    bool m_hasPrevViewProjection{ false };

    /// @brief Monotonic render-frame counter driving Halton TAA camera jitter.
    gp::UInt32 m_renderFrameIndex{ 0u };

    /// @brief Deferred scene renderer, registered as an RDG feature.
    renderer::DeferredRenderer m_deferredRenderer{};

    /// @brief Editor shell UI.
    EditorUI m_ui{};
};

}   // namespace gp::editor
