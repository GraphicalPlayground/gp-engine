// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Application.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "scene/CubeRenderer.hpp"
#include "scene/RenderScene.hpp"
#include "scene/SandboxScene.hpp"
#include "ui/EditorUI.hpp"

namespace gp::editor
{

/// @brief Sandbox editor host: wires HAL input, the editor UI and the temporary cube renderer into the frame loop.
/// @details Owns no logic of its own beyond orchestration and input routing:
///          - `EditorUI` builds the ImGui frame and decides which input it captures;
///          - `OrbitCamera` / `SandboxScene` hold the simulated state;
///          - `RenderScene` holds the glTF scene loaded at startup (`-scene=<vfs uri>`, DamagedHelmet by default);
///          - `CubeRenderer` records and presents the frame (ImGui composited in the same pass);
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
    /// @note Logs subsystem readiness, then creates the cube renderer (fatal on failure) and the UI (non-fatal).
    [[nodiscard]] virtual bool onInitialize() noexcept override;

    /// @copydoc gp::Application::onUpdate()
    virtual void onUpdate(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onRender()
    /// @note Polls shader hot-reload, then records and presents the frame.
    virtual void onRender(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onShutdown()
    /// @note Releases UI RHI resources before the renderer drains the GPU and flushes the deletion queues.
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

    /// @brief Sandbox scene state (camera, animation clock, wireframe).
    SandboxScene m_scene{};

    /// @brief Flat GPU scene loaded from glTF at startup (empty: the renderer falls back to the cube demo).
    RenderScene m_renderScene{};

    /// @brief Temporary Vulkan cube renderer.
    CubeRenderer m_renderer{};

    /// @brief Editor shell UI.
    EditorUI m_ui{};
};

}   // namespace gp::editor
