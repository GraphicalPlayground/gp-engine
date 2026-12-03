// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorApplication.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "console/IConsoleManager.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "EditorLog.hpp"
#include "miscellaneous/CommandLine.hpp"
#include "modules/ModuleManager.hpp"
#include "profiling/Profiler.hpp"
#include "profiling/ProfilingControl.hpp"
#include "RDGBuilder.hpp"
#include "RDGHost.hpp"
#include "RDGPassBuilder.hpp"
#include "sandbox/SandboxDemos.hpp"
#include "scene/GltfSceneLoader.hpp"
#include "SceneTextures.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "window/IWindow.hpp"

namespace gp::editor
{

namespace
{

/// @brief Scene loaded when no `-scene=<vfs uri>` argument is given (the first milestone asset).
constexpr gp::StringView kDefaultSceneUri = "game://models/DamagedHelmet/glTF/DamagedHelmet.gltf";

/// @brief Pass-registry feature name of the editor's scene-view setup callback.
constexpr gp::StringView kSceneViewFeature = "EditorSceneView";

/// @brief Pass-registry feature name of the deferred renderer.
constexpr gp::StringView kDeferredFeature = "DeferredRenderer";

/// @brief The overlay pass carries no data: ImGui's draw data is global.
struct OverlayPassData
{};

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
    if (!m_renderer.initialize(getModuleManager(), jobSystem))
    {
        return false;
    }

    // Callbacks run in registration order: the view target must be on the blackboard before the deferred renderer.
    rdg::RDGHost& host = getRDGHost();
    if (host.isInitialized())
    {
        host.getPassRegistry().registerPass(rdg::RDGHost::makeFeatureId(kSceneViewFeature), &publishSceneView, this);
        m_deferredRenderer.registerPasses(host, rdg::RDGHost::makeFeatureId(kDeferredFeature));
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
    // Sized from the Viewport panel of the last UI frame, before this frame's UI samples it.
    m_renderer.updateSceneTarget(m_ui.getViewportPixelWidth(), m_ui.getViewportPixelHeight());

    gp::hal::IWindow* const mainWindow = getMainWindow();
    const gp::hal::Extent2D framebufferSize =
        (mainWindow != nullptr) ? mainWindow->getFramebufferSize() : gp::hal::Extent2D{};
    EditorUIFrame uiFrame{};
    uiFrame.timeStats = &timeStats;
    uiFrame.scene = &m_scene;
    uiFrame.mainWindow = mainWindow;
    uiFrame.rhiName = (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None");
    uiFrame.viewportWidth = framebufferSize.width;
    uiFrame.viewportHeight = framebufferSize.height;
    uiFrame.sceneTexture = m_renderer.getSceneTexture();
    m_ui.update(uiFrame);

    // The Viewport panel is an ImGui window, so ImGui always "wants" input over it: hand it back to the scene there.
    // Without the UI both sizes stay 0 and the scene renders straight into the swapchain.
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

    // The deferred targets (and the scene depth the forward pass loads) must match the color target they end in.
    gp::UInt32 targetWidth = 0u;
    gp::UInt32 targetHeight = 0u;
    if (const gp::rhi::resource::Texture* const sceneTexture = m_renderer.getSceneTexture())
    {
        targetWidth = sceneTexture->getSizeX();
        targetHeight = sceneTexture->getSizeY();
    }
    else if (const gp::hal::IWindow* const window = getMainWindow())
    {
        const gp::hal::Extent2D size = window->getFramebufferSize();
        targetWidth = size.width;
        targetHeight = size.height;
    }
    if (targetWidth > 0u && targetHeight > 0u)
    {
        renderer::DeferredRendererSettings& settings = m_deferredRenderer.getRendererSettings();
        settings.renderWidth = targetWidth;
        settings.renderHeight = targetHeight;
    }
}

void EditorApplication::onBuildRDG(
    rdg::RDGBuilder& builder,
    const rdg::RDGTextureHandle backBuffer,
    [[maybe_unused]] const ApplicationFrameContext& frameContext
) noexcept
{
    const renderer::SceneTextures* const sceneTextures = builder.getBlackboard().tryGet<renderer::SceneTextures>();
    if (sceneTextures != nullptr)
    {
        m_renderer.addForwardPass(
            builder, sceneTextures->sceneColor, sceneTextures->sceneDepth, m_scene, m_renderScene
        );
    }

    if (!m_ui.isInitialized() || !backBuffer.isValid())
    {
        return;
    }

    // ImGui's upload phase must run outside any render pass: recorded now, it precedes every pass of the graph.
    m_ui.getLayer().prepareRender(gp::rhi::command::getImmediateCommandList());

    const renderer::SceneViewOutput* const viewOutput = builder.getBlackboard().tryGet<renderer::SceneViewOutput>();
    const rdg::RDGTextureHandle sceneView = (viewOutput != nullptr) ? viewOutput->colorTarget : rdg::RDGTextureHandle{};
    gp::imgui::ImGuiLayer* const layer = &m_ui.getLayer();
    static_cast<void>(builder.addPass<OverlayPassData>(
        "EditorOverlay",
        rdg::RDGPassFlags::Raster,
        [backBuffer, sceneView](rdg::RDGPassBuilder& passBuilder, OverlayPassData&) -> void
    {
        // With an offscreen scene the backbuffer holds only the UI; otherwise the UI composites over the scene.
        const bool isSceneOffscreen = sceneView.isValid();
        static_cast<void>(passBuilder.writeRenderTarget(
            0u,
            backBuffer,
            isSceneOffscreen ? gp::rhi::command::RenderTargetLoadAction::Clear
                             : gp::rhi::command::RenderTargetLoadAction::Load,
            gp::rhi::command::RenderTargetStoreAction::Store
        ));
        if (isSceneOffscreen)
        {
            // Sampled by the Viewport panel's `ImGui::Image()`.
            static_cast<void>(passBuilder.readTexture(sceneView, gp::rhi::sync::ResourceAccess::SRVGraphicsPixel));
        }
    },
        [layer](const rdg::RDGPassExecutionContext& ctx, const OverlayPassData&) -> void
    {
        layer->renderInPass(ctx.cmdList);
    }
    ));
}

void EditorApplication::publishSceneView(
    rdg::RDGBuilder& builder, [[maybe_unused]] const rdg::RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    gp::rhi::resource::Texture* const sceneTexture =
        static_cast<EditorApplication*>(userData)->m_renderer.getSceneTexture();
    if (sceneTexture == nullptr)
    {
        return;
    }

    // Leaves the graph in the SRV state it entered with, ready for next frame's UI and import.
    const rdg::RDGTextureHandle colorTarget = builder.importExternalTexture(
        "SceneViewportColor",
        sceneTexture,
        gp::rhi::sync::ResourceAccess::SRVGraphics,
        gp::rhi::sync::ResourceAccess::SRVGraphics
    );
    builder.getBlackboard().create<renderer::SceneViewOutput>().colorTarget = colorTarget;
}

void EditorApplication::onShutdown() noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnShutdown", GP_U32_COLOR_RED, profiling::ProfilingControl::isZonesEnabled()
    );

    rdg::RDGHost& host = getRDGHost();
    if (host.isInitialized())
    {
        static_cast<void>(host.getPassRegistry().unregisterFeature(rdg::RDGHost::makeFeatureId(kDeferredFeature)));
        static_cast<void>(host.getPassRegistry().unregisterFeature(rdg::RDGHost::makeFeatureId(kSceneViewFeature)));
    }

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
