// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorApplication.hpp"
#include "console/IConsoleManager.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "EditorLog.hpp"
#include "miscellaneous/CommandLine.hpp"
#include "modules/ModuleManager.hpp"
#include "profiling/Profiler.hpp"
#include "profiling/ProfilingControl.hpp"
#include "sandbox/SandboxDemos.hpp"
#include "scene/GltfSceneLoader.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "window/IWindow.hpp"

namespace gp::editor
{

namespace
{

/// @brief Scene loaded when no `-scene=<vfs uri>` argument is given (the first milestone asset).
constexpr gp::StringView kDefaultSceneUri = "game://models/DamagedHelmet/glTF/DamagedHelmet.gltf";

}   // namespace

bool EditorApplication::onInitialize() noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnInitialize", GP_U32_COLOR_PURPLE, profiling::ProfilingControl::isZonesEnabled()
    );

    // TODO(vfs): Mount editor-only content schemes here (e.g., `editor://` pointing to the editor resources root,
    //            plus any active project or developer override layers) once the editor asset directory layout is
    //            defined. The six base ADR-0044 schemes (`engine://`, `game://`, `user://`, `appdata://`,
    //            `cache://`, `temp://`) are already mounted by `Application::initializeInternal()`.
    logStartupReport();

    gp::thread::JobSystem* const jobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
    if (!m_renderer.initialize(getMainWindow(), getModuleManager(), jobSystem))
    {
        return false;
    }

    if (m_renderer.isReady())
    {
        // Non-fatal: a missing or broken asset leaves the scene empty and the cube demo on screen.
        const gp::StringView sceneUri = CommandLine::getValue("scene", kDefaultSceneUri);
        if (!loadGltfScene(sceneUri, m_renderScene))
        {
            GP_LOG_WARNING(LogEditor, "glTF scene '{}' not loaded; showing the cube demo.", sceneUri);
        }

        (void)m_ui.initialize(getMainWindow(), getConsoleManager());
    }
    else
    {
        GP_LOG_INFO(LogEditor, "Editor UI skipped (no active Vulkan presentation).");
    }

    GP_LOG_INFO(
        LogEditor,
        "Controls: Arrow keys / Mouse left-drag orbit cube | Mouse wheel zoom | 'Space' wireframe | 'ESC'/'Q' exit | 'F1'/'`' console shell."
    );
    return true;
}

void EditorApplication::onUpdate(const gp::time::FrameTimeStats& timeStats) noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnUpdate", GP_U32_COLOR_GREEN, profiling::ProfilingControl::isZonesEnabled()
    );

    // UI first so capture flags reflect this frame's hover/focus, and so early returns never leave a frame open.
    const gp::rhi::DynamicRHI* const activeRHI = getDynamicRHI();
    EditorUIFrame uiFrame{};
    uiFrame.timeStats = &timeStats;
    uiFrame.scene = &m_scene;
    uiFrame.mainWindow = getMainWindow();
    uiFrame.rhiName = (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None");
    uiFrame.viewportWidth = m_renderer.getViewportWidth();
    uiFrame.viewportHeight = m_renderer.getViewportHeight();
    uiFrame.sceneTexture = m_renderer.getSceneTexture();
    m_ui.update(uiFrame);

    // The Viewport panel is an ImGui window, so ImGui always "wants" input over it: hand it back to the scene there.
    // Without the UI both sizes stay 0 and the renderer draws the scene straight into the swapchain.
    m_renderer.requestSceneTargetSize(m_ui.getViewportPixelWidth(), m_ui.getViewportPixelHeight());
    const bool isMouseCaptured = m_ui.getLayer().wantsMouseCapture() && !m_ui.isViewportMouseOwner();
    // The viewport holds no text field, so while it has focus every key belongs to the scene.
    const bool isKeyboardCaptured = m_ui.getLayer().wantsKeyboardCapture() && !m_ui.isViewportFocused();
    const gp::hal::input::IInputSystem& input = getInput();

    // Edge-triggered and suppressed while a widget owns the keyboard (typing 'q'; Esc also closes the console).
    if (m_ui.consumeQuitRequest() ||
        (!isKeyboardCaptured && (input.wasScancodeJustPressed(gp::hal::input::Scancode::Escape) ||
                                 input.wasScancodeJustPressed(gp::hal::input::Scancode::Q))))
    {
        GP_LOG_INFO(LogEditor, "Exit requested. Shutting down...");
        requestQuit();
        return;
    }

    // TEMP: F1 drops into the stdin shell (Grave too when the UI, which owns Grave for its console, is unavailable).
    if (!isKeyboardCaptured &&
        (input.wasScancodeJustPressed(gp::hal::input::Scancode::F1) ||
         (!m_ui.isInitialized() && input.wasScancodeJustPressed(gp::hal::input::Scancode::Grave))))
    {
        runStdinShell(*this);
        return;
    }

    if (!isKeyboardCaptured && input.wasKeyJustPressed(gp::hal::input::Keycode::Space))
    {
        m_scene.isWireframe = !m_scene.isWireframe;
        GP_LOG_INFO(LogEditor, "[TEMP] Wireframe mode: {}", m_scene.isWireframe ? "ON" : "OFF");
    }

    m_scene.elapsedTime += timeStats.unscaledDeltaTime * m_scene.animationSpeed;
    m_scene.camera.updateFromInput(input, timeStats.unscaledDeltaTime, !isKeyboardCaptured, !isMouseCaptured);

    updateSandboxDemos(*this, timeStats, isKeyboardCaptured);
}

void EditorApplication::onRender([[maybe_unused]] const gp::time::FrameTimeStats& timeStats) noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnRender", GP_U32_COLOR_BLUE, profiling::ProfilingControl::isZonesEnabled()
    );

    m_renderer.updateHotReload();
    if (gp::hal::IWindow* const window = getMainWindow())
    {
        m_renderer.render(m_scene, m_renderScene, *window, m_ui.getLayer());
    }
}

void EditorApplication::onShutdown() noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnShutdown", GP_U32_COLOR_RED, profiling::ProfilingControl::isZonesEnabled()
    );

    // ImGui and the glTF scene own RHI textures and buffers: release them before the renderer flushes the queues.
    m_ui.shutdown();
    m_renderScene.reset();
    m_renderer.shutdown();
    GP_LOG_INFO(LogEditor, "Application shut down cleanly.");
}

void EditorApplication::onKeyboardEvent(const hal::event::KeyboardEvent& ev) noexcept
{
    (void)m_ui.getLayer().processKeyboardEvent(ev);
}

void EditorApplication::onMouseEvent(const hal::event::MouseEvent& ev) noexcept
{
    (void)m_ui.getLayer().processMouseEvent(ev);
}

void EditorApplication::onTextInputEvent(const hal::event::TextInputEvent& ev, const gp::StringView utf8Text) noexcept
{
    (void)m_ui.getLayer().processTextInputEvent(ev, utf8Text);
}

void EditorApplication::onWindowEvent(const hal::event::WindowEvent& ev) noexcept
{
    m_ui.getLayer().processWindowEvent(ev);
}

void EditorApplication::logStartupReport() noexcept
{
    GP_LOG_INFO(LogEditor, "VirtualFileSystem Ready ({} active mounts).", gp::vfs::VirtualFileSystem::getMountCount());

    const gp::console::IConsoleManager& consoleMgr = getConsoleManager();
    GP_LOG_INFO(
        LogEditor,
        "Console CVar Registry Ready ({} CVars, {} Commands).",
        consoleMgr.getVariableCount(),
        consoleMgr.getCommandCount()
    );

    gp::modules::ModuleManager& moduleMgr = getModuleManager();
    GP_LOG_INFO(
        LogEditor,
        "ModuleManager Ready ({} loaded, {} registered).",
        moduleMgr.getLoadedModuleCount(),
        moduleMgr.getRegisteredModuleCount()
    );

    if (isRHIInitialized())
    {
        const gp::rhi::DynamicRHI* const activeRHI = getDynamicRHI();
        GP_LOG_INFO(
            LogEditor,
            "RHI Backend Ready: {} (module='{}', nullRHI={}).",
            (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None"),
            getLoadedRHIModuleName(),
            gp::rhi::getRHIGlobals().usingNullRHI
        );
    }

    const gp::UInt32 argumentCount = CommandLine::getArgumentCount();
    for (gp::UInt32 i = 0u; i < argumentCount; ++i)
    {
        GP_LOG_INFO(LogEditor, "Command-line argument [{}]: {}", i, CommandLine::getArgument(i));
    }

    GP_LOG_INFO(LogEditor, "========================================================");
    GP_LOG_INFO(LogEditor, "  GP Engine: EditorApplication Initialized Successfully ");
    GP_LOG_INFO(LogEditor, "========================================================");

    if (const gp::hal::IDisplay* const primary = getBackend()->getPrimaryDisplay())
    {
        const gp::hal::DisplayMode& mode = primary->getCurrentMode();
        GP_LOG_INFO(
            LogDisplay,
            "Primary Monitor: {} ({}x{} @ {:.2f} Hz)",
            primary->getName(),
            mode.resolution.width,
            mode.resolution.height,
            mode.refreshRate
        );
    }

    if (getJobSystem().isInitialized())
    {
        GP_LOG_INFO(
            LogEditor,
            "JobSystem Workers: {} (Total Slots: {} | Standard Fibers: {} | Large Fibers: {})",
            getJobSystem().getWorkerThreadCount(),
            getJobSystem().getTotalWorkerSlotCount(),
            getJobSystem().getStandardFiberCapacity(),
            getJobSystem().getLargeFiberCapacity()
        );
    }

    if (getFileSink().isOpen())
    {
        GP_LOG_INFO(LogEditor, "File log sink active: {}", getFileSink().getFilePath());
    }
}

}   // namespace gp::editor
