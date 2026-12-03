// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Application.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "DeferredRenderer.hpp"
#include "scene/ForwardSceneRenderer.hpp"
#include "scene/RenderScene.hpp"
#include "scene/SandboxScene.hpp"
#include "ui/EditorUI.hpp"

namespace gp::editor
{

/// @brief Sandbox editor host: wires HAL input, the editor UI and the RDG scene renderers into the frame loop.
/// @details Owns no logic of its own beyond orchestration and input routing:
///          - `EditorUI` builds the ImGui frame and decides which input it captures;
///          - `OrbitCamera` / `SandboxScene` hold the simulated state;
///          - `RenderScene` holds the glTF scene loaded at startup (`-scene=<vfs uri>`, DamagedHelmet by default);
///          - `DeferredRenderer` (an RDG feature) renders the scene into the Viewport texture or the backbuffer;
///          - `ForwardSceneRenderer` adds the glTF / cube forward pass on top, and ImGui is the last RDG pass;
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
    /// @note Logs subsystem readiness, creates the forward renderer (fatal on failure) and the UI (non-fatal), then
    ///       registers the scene-view and deferred features with the RDG host.
    [[nodiscard]] virtual bool onInitialize() noexcept override;

    /// @copydoc gp::Application::onUpdate()
    virtual void onUpdate(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onRender()
    /// @note Polls shader hot-reload and sizes the deferred renderer to the scene target, before the RDG frame.
    virtual void onRender(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onBuildRDG()
    /// @note Runs after the registered features: adds the forward scene pass and the ImGui overlay pass.
    virtual void onBuildRDG(
        rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, const ApplicationFrameContext& frameContext
    ) noexcept override;

    /// @copydoc gp::Application::onShutdown()
    /// @note Drops the RDG features, then releases UI RHI resources before the renderer drains the GPU and flushes the
    ///       deletion queues.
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

    /// @brief Pass-registry callback run before the deferred renderer: imports the Viewport texture and publishes it
    ///        as `renderer::SceneViewOutput`, so the scene lands there instead of on the backbuffer.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] backBuffer Imported swapchain backbuffer (unused).
    /// @param[in] userData The `EditorApplication`.
    static void publishSceneView(rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Sandbox scene state (camera, animation clock, wireframe).
    SandboxScene m_scene{};

    /// @brief Flat GPU scene loaded from glTF at startup (empty: the renderer falls back to the cube demo).
    RenderScene m_renderScene{};

    /// @brief Forward pass for the glTF scene / cube demo, plus the Viewport panel's color target.
    ForwardSceneRenderer m_renderer{};

    /// @brief Deferred scene renderer, registered as an RDG feature.
    renderer::DeferredRenderer m_deferredRenderer{};

    /// @brief Editor shell UI.
    EditorUI m_ui{};
};

}   // namespace gp::editor
