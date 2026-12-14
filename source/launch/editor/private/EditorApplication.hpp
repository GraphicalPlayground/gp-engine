// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Application.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "Engine.hpp"
#include "scene/EditorOverlayRenderer.hpp"
#include "scene/EditorShaderLibrary.hpp"
#include "scene/SandboxScene.hpp"
#include "scene/TransformGizmo.hpp"
#include "ui/EditorUI.hpp"

namespace gp::editor
{

/// @brief Sandbox editor host: wires HAL input, the editor UI and the RDG scene renderers into the frame loop.
/// @details Owns no logic of its own beyond orchestration and input routing:
///          - `EditorUI` builds the ImGui frame and decides which input it captures;
///          - `ViewportCamera` / `SandboxScene` hold the simulated state;
///          - `engine::Engine` holds the ECS scene spawned from the glTF file loaded at startup (`-scene=<vfs uri>`,
///            DamagedHelmet by default) or the built-in cube demo when it fails to load, and renders it through its
///            deferred renderer into the Viewport texture or the backbuffer;
///          - `EditorShaderLibrary` compiles the engine shaders into the RDG host's registry and hot-reloads them;
///          - a viewport click selects the mesh or point light under the mouse (`pickEntity()`), and
///            `TransformGizmo` edits the selection with translate / rotate / scale handles (W / E / R);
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

    /// @brief Pass-registry callback run before the engine's features: when the Viewport texture exists, imports it as
    ///        `renderer::SceneViewOutput` so the scene lands there instead of on the backbuffer.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] backBuffer Imported swapchain backbuffer (unused).
    /// @param[in] userData The `EditorApplication`.
    static void publishSceneView(rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Returns the entity the transform gizmo edits: the Outliner selection, except the viewport camera.
    /// @return Edited entity, or an invalid one.
    [[nodiscard]] ecs::Entity getGizmoEntity() const noexcept;

    /// @brief Spawns the sandbox entities: viewport camera, sun and orbiting point light.
    void spawnSandboxEntities() noexcept;

    /// @brief Writes the sandbox entities (camera, cube spin, orbiting light), runs the engine, then sets the
    ///        editor-owned view fields (wireframe, debug views) and the gizmo view-projection.
    /// @param[in] deltaSeconds Frame delta time in seconds.
    void buildSceneView(gp::Float32 deltaSeconds) noexcept;

    /// @brief Sandbox scene state (camera, animation clock, wireframe).
    SandboxScene m_scene{};

    /// @brief Scene, render mirror, GPU resources and deferred renderer.
    engine::Engine m_engine{};

    /// @brief Entity driven by the viewport camera.
    ecs::Entity m_cameraEntity{};

    /// @brief The cube demo's spinning entity (invalid for a glTF scene).
    ecs::Entity m_animatedEntity{};

    /// @brief The orbiting point light, moved every frame.
    ecs::Entity m_pointLightEntity{};

    /// @brief True until the camera has framed the loaded scene (its world bounds exist after the first update).
    bool m_shouldFrameScene{ false };

    /// @brief Shader compiler front end and hot-reload bridge of the RDG host.
    EditorShaderLibrary m_shaders{};

    /// @brief Forward gizmo pass, plus the Viewport panel's color target.
    EditorOverlayRenderer m_overlay{};

    /// @brief Translate / rotate / scale gizmo of the selected entity.
    TransformGizmo m_gizmo{};

    /// @brief Column-major unjittered view-projection of this frame (gizmo markers).
    gp::Float32 m_viewProjection[16]{};

    /// @brief Editor shell UI.
    EditorUI m_ui{};
};

}   // namespace gp::editor
