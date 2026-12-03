// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorApplication.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "console/IConsoleManager.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DeviceEnums.hpp"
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
#include <cmath>
#include <cstring>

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

/// @brief Checks whether the editor can render: an initialized, non-null Vulkan RHI (the `shaderc` target it wires).
/// @return True when shaders can be compiled and drawn.
[[nodiscard]] bool canRenderScene() noexcept
{
    const gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    return gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized &&
           !gp::rhi::getRHIGlobals().usingNullRHI && rhi != nullptr &&
           rhi->getInterfaceType() == gp::rhi::InterfaceType::Vulkan;
}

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

    rdg::RDGHost& host = getRDGHost();
    if (host.isInitialized() && canRenderScene())
    {
        gp::thread::JobSystem* const jobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
        if (!m_shaders.initialize(host, getModuleManager(), jobSystem) ||
            !m_overlay.initialize(host, m_shaders.getGizmoVertexShader(), m_shaders.getGizmoPixelShader()))
        {
            return false;
        }
        m_deferredRenderer.getRendererSettings().shaders = m_shaders.getDeferredShaders();
    }
    else
    {
        GP_LOG_INFO(LogEditor, "Scene rendering skipped (RHI inactive, NullRHI, or not Vulkan).");
    }

    // Callbacks run in registration order: the view must be on the blackboard before the deferred renderer.
    if (host.isInitialized())
    {
        host.getPassRegistry().registerPass(rdg::RDGHost::makeFeatureId(kSceneViewFeature), &publishSceneView, this);
        m_deferredRenderer.registerPasses(host, rdg::RDGHost::makeFeatureId(kDeferredFeature));
    }

    if (m_overlay.isReady())
    {
        // Non-fatal: a missing or broken asset falls back to the cube demo.
        const gp::StringView sceneUri = CommandLine::getValue("scene", kDefaultSceneUri);
        if (!loadGltfScene(sceneUri, m_renderScene))
        {
            GP_LOG_WARNING(LogEditor, "glTF scene '{}' not loaded; showing the cube demo.", sceneUri);
            m_isDemoScene = loadDemoScene(m_renderScene);
        }

        (void)m_ui.initialize(getMainWindow(), getConsoleManager());
    }
    else
    {
        GP_LOG_INFO(LogEditor, "Editor UI skipped (no active Vulkan presentation).");
    }

    GP_LOG_INFO(
        LogEditor,
        "Controls: RMB+Drag look | RMB+WASD/QE fly (Shift boost, Wheel speed) | MMB pan | LMB/Arrows orbit | Wheel zoom | 'F' reset | 'Space' wireframe | 'ESC' exit | 'F1'/'`' console."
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
    m_overlay.updateSceneTarget(m_ui.getViewportPixelWidth(), m_ui.getViewportPixelHeight());

    gp::hal::IWindow* const mainWindow = getMainWindow();
    const gp::hal::Extent2D framebufferSize =
        (mainWindow != nullptr) ? mainWindow->getFramebufferSize() : gp::hal::Extent2D{};
    EditorUIFrame uiFrame{};
    uiFrame.timeStats = &timeStats;
    uiFrame.scene = &m_scene;
    uiFrame.rendererSettings = &m_deferredRenderer.getRendererSettings();
    uiFrame.mainWindow = mainWindow;
    uiFrame.rhiName = (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None");
    uiFrame.viewportWidth = framebufferSize.width;
    uiFrame.viewportHeight = framebufferSize.height;
    uiFrame.sceneTexture = m_overlay.getSceneTexture();
    uiFrame.renderGraph = &getRDGHost().getGraphSnapshot();
    m_ui.update(uiFrame);
    // Copy the compiled graph only while the Render Graph panel can show it.
    getRDGHost().setGraphSnapshotEnabled(m_ui.isRenderGraphPanelVisible());

    // The Viewport panel is an ImGui window, so ImGui always "wants" input over it: hand it back to the scene there.
    // Without the UI both sizes stay 0 and the scene renders straight into the swapchain.
    const bool isMouseCaptured = m_ui.getLayer().wantsMouseCapture() && !m_ui.isViewportMouseOwner();
    // The viewport holds no text field, so while it has focus every key belongs to the scene.
    const bool isKeyboardCaptured = m_ui.getLayer().wantsKeyboardCapture() && !m_ui.isViewportFocused();
    const gp::hal::input::IInputSystem& input = getInput();

    // Edge-triggered and suppressed while a widget owns the keyboard; 'Q' does not quit while flying with RMB held.
    const bool isRightMouseDown = input.getMouse().isButtonDown(gp::hal::input::MouseButton::Right);
    if (m_ui.consumeQuitRequest() ||
        (!isKeyboardCaptured && (input.wasScancodeJustPressed(gp::hal::input::Scancode::Escape) ||
                                 (!isRightMouseDown && input.wasScancodeJustPressed(gp::hal::input::Scancode::Q)))))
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

void EditorApplication::onRender(const gp::time::FrameTimeStats& timeStats) noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnRender", GP_U32_COLOR_BLUE, profiling::ProfilingControl::isZonesEnabled()
    );

    // The deferred targets (and the scene depth the gizmo pass loads) must match the color target they end in.
    gp::UInt32 targetWidth = 0u;
    gp::UInt32 targetHeight = 0u;
    if (const gp::rhi::resource::Texture* const sceneTexture = m_overlay.getSceneTexture())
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
    const gp::Float32 clampedDelta = (timeStats.unscaledDeltaTime > 0.0001f && timeStats.unscaledDeltaTime < 0.1f)
                                         ? timeStats.unscaledDeltaTime
                                         : (1.0f / 60.0f);
    buildSceneView(clampedDelta);
}

void EditorApplication::buildSceneView(const gp::Float32 deltaSeconds) noexcept
{
    const renderer::DeferredRendererSettings& settings = m_deferredRenderer.getRendererSettings();
    const gp::Float32 aspectRatio = static_cast<gp::Float32>(settings.renderWidth) /
                                    static_cast<gp::Float32>((settings.renderHeight > 0u) ? settings.renderHeight : 1u);
    const gp::Float32 time = m_scene.elapsedTime;
    if (m_isDemoScene)
    {
        m_renderScene.worldTransforms[0] = gp::math::Matrix4x4F::rotationY(time * 0.35f);
    }

    renderer::SceneRenderView& view = m_sceneView;
    const gp::math::Matrix4x4F viewProjection = m_scene.camera.buildViewProjection(aspectRatio, view.cameraPosition);
    const gp::math::Matrix4x4F inverseViewProjection = viewProjection.inversed();
    copyMatrixToColumnMajor(viewProjection, view.viewProjection);
    copyMatrixToColumnMajor(inverseViewProjection, view.inverseViewProjection);
    copyMatrixToColumnMajor(m_hasPrevViewProjection ? m_prevViewProjection : viewProjection, view.prevViewProjection);
    view.hasPrevViewProjection = m_hasPrevViewProjection;
    view.nearPlane = 0.1f;
    view.farPlane = 100.0f;
    view.deltaTime = deltaSeconds;
    view.frameIndex = m_renderFrameIndex++;
    m_prevViewProjection = viewProjection;
    m_hasPrevViewProjection = true;
    view.sunDirection[0] = 0.40f;
    view.sunDirection[1] = 0.80f;
    view.sunDirection[2] = 0.45f;
    const gp::Float32 sunLength = std::sqrt(0.40f * 0.40f + 0.80f * 0.80f + 0.45f * 0.45f);
    for (gp::Float32& component: view.sunDirection)
    {
        component /= sunLength;
    }
    view.sunIntensity = 2.0f;
    view.ambientIntensity = 1.0f;
    view.isWireframe = m_scene.isWireframe;
    view.visualization = m_scene.bufferVisualization;
    view.debugInspectTexture = m_scene.debugInspectTexture;

    // One warm point light orbiting the origin, marked by the gizmo pass.
    m_sceneLights.clear();
    renderer::ScenePointLight light{};
    light.position[0] = 1.5f * std::cos(time * 0.9f);
    light.position[1] = 1.25f + 0.35f * std::sin(time * 1.4f);
    light.position[2] = 1.5f * std::sin(time * 0.9f);
    light.radius = 6.0f;
    light.color[0] = 1.0f;
    light.color[1] = 0.80f;
    light.color[2] = 0.55f;
    light.intensity = 10.0f;
    m_sceneLights.pushBack(light);

    // Flatten instances into draws: one linear walk, every lookup an index into a contiguous array.
    const bool hasPrevTransforms = m_prevWorldTransforms.size() == m_renderScene.worldTransforms.size();
    m_sceneDraws.clear();
    m_sceneDraws.reserve(m_renderScene.instanceMeshIndices.size());
    for (gp::USize instance = 0u; instance < m_renderScene.instanceMeshIndices.size(); ++instance)
    {
        const RenderMesh& mesh = m_renderScene.meshes[m_renderScene.instanceMeshIndices[instance]];
        const RenderMaterial& material = m_renderScene.materials[mesh.materialIndex];
        renderer::SceneMeshDraw draw{};
        draw.vertexBuffer = m_renderScene.vertexBuffer.get();
        draw.indexBuffer = m_renderScene.indexBuffer.get();
        draw.vertexCount = mesh.vertexCount;
        draw.indexCount = mesh.indexCount;
        draw.firstIndex = mesh.firstIndex;
        draw.baseVertex = mesh.baseVertex;
        draw.baseColorTexture = m_renderScene.textures[material.baseColorTextureIndex].get();
        draw.metallicRoughnessTexture = m_renderScene.textures[material.metallicRoughnessTextureIndex].get();
        draw.normalTexture = m_renderScene.textures[material.normalTextureIndex].get();
        draw.occlusionTexture = m_renderScene.textures[material.occlusionTextureIndex].get();
        draw.emissiveTexture = m_renderScene.textures[material.emissiveTextureIndex].get();
        const gp::math::Matrix4x4F& worldMatrix = m_renderScene.worldTransforms[instance];
        copyMatrixToColumnMajor(worldMatrix, draw.worldTransform);
        if (hasPrevTransforms)
        {
            copyMatrixToColumnMajor(m_prevWorldTransforms[instance], draw.prevWorldTransform);
            draw.hasPrevWorldTransform = true;
        }
        std::memcpy(draw.baseColorFactor, material.baseColorFactor, sizeof(draw.baseColorFactor));
        std::memcpy(draw.emissiveFactor, material.emissiveFactor, sizeof(draw.emissiveFactor));
        draw.metallicFactor = material.metallicFactor;
        draw.roughnessFactor = material.roughnessFactor;
        draw.normalScale = material.normalScale;
        draw.occlusionStrength = material.occlusionStrength;
        draw.alphaCutoff = material.alphaCutoff;
        const gp::math::Vector3<gp::Float32> localCenter(
            mesh.localBoundsCenter[0], mesh.localBoundsCenter[1], mesh.localBoundsCenter[2]
        );
        const gp::math::Vector3<gp::Float32> worldCenter = worldMatrix.transformPoint(localCenter);
        draw.worldBoundsCenter[0] = worldCenter.x;
        draw.worldBoundsCenter[1] = worldCenter.y;
        draw.worldBoundsCenter[2] = worldCenter.z;
        const gp::math::Vector3<gp::Float32> scale = worldMatrix.getScale();
        const gp::Float32 maxScale =
            (scale.x > scale.y) ? ((scale.x > scale.z) ? scale.x : scale.z) : ((scale.y > scale.z) ? scale.y : scale.z);
        draw.worldBoundsRadius = mesh.localBoundsRadius * maxScale;
        m_sceneDraws.pushBack(draw);
    }
    m_prevWorldTransforms = m_renderScene.worldTransforms;
    view.draws = gp::ConstVectorView<renderer::SceneMeshDraw>(m_sceneDraws.data(), m_sceneDraws.size());
    view.lights = gp::ConstVectorView<renderer::ScenePointLight>(m_sceneLights.data(), m_sceneLights.size());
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
        m_overlay.addGizmoPass(builder, sceneTextures->sceneColor, sceneTextures->sceneDepth, m_sceneView);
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
    EditorApplication& application = *static_cast<EditorApplication*>(userData);
    if (application.m_overlay.isReady())
    {
        builder.getBlackboard().create<renderer::SceneRenderView>() = application.m_sceneView;
    }

    gp::rhi::resource::Texture* const sceneTexture = application.m_overlay.getSceneTexture();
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
        const rdg::RDGFeatureId deferredFeature = rdg::RDGHost::makeFeatureId(kDeferredFeature);
        m_deferredRenderer.unregisterPasses(host, deferredFeature);
        static_cast<void>(host.getPassRegistry().unregisterFeature(deferredFeature));
        static_cast<void>(host.getPassRegistry().unregisterFeature(rdg::RDGHost::makeFeatureId(kSceneViewFeature)));
    }

    // Everything below owns RHI objects: release them all, then drain the GPU and flush the deletion queues once.
    const bool isRHIAlive = gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized;
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    }
    m_overlay.shutdown();
    m_shaders.shutdown();
    m_ui.shutdown();
    m_sceneDraws.clear();
    m_sceneLights.clear();
    m_sceneView = renderer::SceneRenderView{};
    m_renderScene.reset();
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        gp::rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
    }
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
