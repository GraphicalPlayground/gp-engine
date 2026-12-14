// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Application.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "Engine.hpp"
#include "scene/EditorShaderLibrary.hpp"

namespace gp::standalone
{

/// @brief Shipping-style host: loads one scene (`-scene=<vfs uri>`) and renders it from a fixed camera.
/// @details No UI, no gizmos, no sandbox logic: `engine::Engine` owns the scene and the deferred renderer, which draws
///          straight into the backbuffer. The camera frames the scene bounds once, then stays put. `ESC` quits.
class StandaloneApplication final : public gp::Application
{
public:
    /// @brief Inherit parent constructors.
    using gp::Application::Application;

    /// @copydoc gp::Application::~Application()
    virtual ~StandaloneApplication() noexcept override = default;

protected:
    /// @copydoc gp::Application::onInitialize()
    /// @note Compiles the shaders (fatal on failure), then spawns the sun, the camera and the scene. A scene that fails
    ///       to load is logged and leaves an empty world.
    [[nodiscard]] virtual bool onInitialize() noexcept override;

    /// @copydoc gp::Application::onUpdate()
    /// @note Quits on `ESC`.
    virtual void onUpdate(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onRender()
    /// @note Sizes the renderer to the window, runs the engine, and frames the camera after the first update.
    virtual void onRender(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onShutdown()
    /// @note Drains the GPU before releasing the engine and the shaders.
    virtual void onShutdown() noexcept override;

private:
    /// @brief Shader compiler bridge (shared with the editor until shaders are cooked).
    editor::EditorShaderLibrary m_shaders{};

    /// @brief Scene, render mirror, GPU resources and deferred renderer.
    engine::Engine m_engine{};

    /// @brief The fixed camera.
    ecs::Entity m_cameraEntity{};

    /// @brief True until the camera has framed the scene (world bounds exist after the first update).
    bool m_shouldFrameScene{ false };
};

}   // namespace gp::standalone
