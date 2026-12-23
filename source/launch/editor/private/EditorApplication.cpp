// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorApplication.hpp"
#include "builder/RDGBlackboard.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"        // IWYU pragma: keep
#include "core/ResourceDeletionQueue.hpp"
#include "deferred/SceneTextures.hpp"
#include "device/DeviceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "EditorLog.hpp"
#include "execution/RDGHost.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "miscellaneous/CommandLine.hpp"
#include "modules/ModuleManager.hpp"
#include "profiling/Profiler.hpp"
#include "profiling/ProfilingControl.hpp"
#include "sandbox/SandboxDemos.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/NameComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/CookedScene.hpp"
#include "scene/EntityPicker.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "window/IWindow.hpp"
#include "world/World.hpp"
#include <cmath>

namespace gp::editor
{

namespace
{

/// @brief Scene loaded when no `-scene=<vfs uri>` argument is given (the first milestone asset).
constexpr gp::StringView kDefaultSceneUri = "game://models/2.0/DamagedHelmet/glTF/DamagedHelmet.gltf";

/// @brief Pass-registry feature name of the editor's scene-view setup callback.
constexpr gp::StringView kSceneViewFeature = "EditorSceneView";

/// @brief Checks whether the editor can render: an initialized, non-null Vulkan RHI (the `shaderc` target it wires).
/// @return True when shaders can be compiled and drawn.
[[nodiscard]] bool canRenderScene() noexcept
{
    const gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    return gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized &&
           !gp::rhi::getRHIGlobals().usingNullRHI && rhi != nullptr &&
           rhi->getInterfaceType() == gp::rhi::InterfaceType::Vulkan;
}

/// @brief Range of the orbiting point light for a scene framed at the default distance.
constexpr gp::Float32 kPointLightRange = 6.0f;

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
    }
    else
    {
        GP_LOG_INFO(LogEditor, "Scene rendering skipped (RHI inactive, NullRHI, or not Vulkan).");
    }

    // Callbacks run in registration order: the viewport target must be on the blackboard before the engine's
    // deferred renderer, which the engine registers after its own scene inputs.
    if (host.isInitialized())
    {
        host.getPassRegistry().registerPass(rdg::RDGHost::makeFeatureId(kSceneViewFeature), &publishSceneView, this);
    }
    gp::thread::JobSystem* const engineJobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
    m_engine.initialize(host, m_overlay.isReady() ? &m_shaders.getDeferredShaders() : nullptr, engineJobSystem);

    if (m_engine.getResources() != nullptr)
    {
        spawnSandboxEntities();

        // Non-fatal: a missing or broken asset falls back to the cube demo, and an empty world after that.
        gp::thread::JobSystem* const cookJobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
        const gp::StringView sceneUri = CommandLine::getValue("scene", kDefaultSceneUri);
        if (!loadCookedScene(sceneUri, m_engine, m_animatedEntity, cookJobSystem))
        {
            GP_LOG_ERROR(LogEditor, "Neither scene '{}' nor the cube demo could be loaded.", sceneUri);
        }
        m_shouldFrameScene = true;

        (void)m_ui.initialize(getMainWindow(), getConsoleManager());
    }
    else
    {
        GP_LOG_INFO(LogEditor, "Editor UI skipped (no active Vulkan presentation).");
    }

    GP_LOG_INFO(
        LogEditor,
        "Controls: RMB+Drag look | RMB+WASD/QE fly (Shift boost, Wheel speed) | MMB pan | LMB/Arrows orbit | Wheel zoom | LMB click select | 'W'/'E'/'R' gizmo move/rotate/scale (LMB drag a handle) | 'F' reset | 'Space' wireframe | 'ESC' exit | 'F1'/'`' console."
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
    uiFrame.rendererSettings = &m_engine.getDeferredRenderer().getRendererSettings();
    uiFrame.mainWindow = mainWindow;
    uiFrame.rhiName = (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None");
    uiFrame.viewportWidth = framebufferSize.width;
    uiFrame.viewportHeight = framebufferSize.height;
    uiFrame.sceneTexture = m_overlay.getSceneTexture();
    uiFrame.renderGraph = &getRDGHost().getGraphSnapshot();
    uiFrame.streamingStats = (m_engine.getAssets() != nullptr) ? &m_engine.getAssets()->getStreamingStats() : nullptr;
    uiFrame.world = &m_engine.getScene().getWorld();
    uiFrame.resources = m_engine.getResources();
    uiFrame.lodStats = &m_engine.getDeferredRenderer().getLodStats();
    uiFrame.dagStats = &m_engine.getDeferredRenderer().getClusterDagStats();
    uiFrame.vgInspect = &m_engine.getDeferredRenderer().getLastVirtualGeometryInspectData();
    uiFrame.vsmStats = &m_engine.getDeferredRenderer().getVsmPoolStats();
    uiFrame.giStats = &m_engine.getDeferredRenderer().getGiStats();
    uiFrame.spatialHashStats = &m_engine.getDeferredRenderer().getSpatialHashStats();
    uiFrame.payloadStats = &m_engine.getDeferredRenderer().getPayloadStats();
    uiFrame.rayTracingCutStats = m_engine.getDeferredRenderer().getClusterRayTracingStats();
    uiFrame.skinningStats = m_engine.getDeferredRenderer().getSkinningStats();
    m_ui.update(uiFrame);
    // Copy the compiled graph only while the Render Graph panel can show it.
    getRDGHost().setGraphSnapshotEnabled(m_ui.isRenderGraphPanelVisible());
    {
        const bool vgVisible = m_ui.isVirtualGeometryPanelVisible();
        const gp::renderer::DeferredRendererSettings& rs = m_engine.getDeferredRenderer().getRendererSettings();
        const gp::UInt32 renderW = (rs.renderWidth > 0u) ? rs.renderWidth : 1u;
        const gp::UInt32 renderH = (rs.renderHeight > 0u) ? rs.renderHeight : 1u;
        const gp::math::Vector2<gp::Float32> uv = m_ui.getViewportMouseUv();
        const bool uvInside = uv.x >= 0.0f && uv.x < 1.0f && uv.y >= 0.0f && uv.y < 1.0f;
        const bool updatePick =
            vgVisible && uvInside && (m_ui.isVirtualGeometryFollowCursorEnabled() || m_ui.wasViewportClicked());
        if (updatePick)
        {
            const gp::UInt32 px = static_cast<gp::UInt32>(uv.x * static_cast<gp::Float32>(renderW));
            const gp::UInt32 py = static_cast<gp::UInt32>(uv.y * static_cast<gp::Float32>(renderH));
            m_engine.getDeferredRenderer().setVirtualGeometryInspectState(true, px, py);
        }
        else
        {
            const gp::renderer::VirtualGeometryPickResult& prev =
                m_engine.getDeferredRenderer().getLastVirtualGeometryInspectData().pick;
            m_engine.getDeferredRenderer().setVirtualGeometryInspectState(vgVisible, prev.pixelX, prev.pixelY);
        }
    }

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

    // W / E / R switch the gizmo (the common editor convention); with RMB held they are fly keys instead.
    if (!isKeyboardCaptured && !isRightMouseDown)
    {
        if (input.wasScancodeJustPressed(gp::hal::input::Scancode::W))
        {
            m_gizmo.setMode(GizmoMode::Translate);
        }
        else if (input.wasScancodeJustPressed(gp::hal::input::Scancode::E))
        {
            m_gizmo.setMode(GizmoMode::Rotate);
        }
        else if (input.wasScancodeJustPressed(gp::hal::input::Scancode::R))
        {
            m_gizmo.setMode(GizmoMode::Scale);
        }
    }

    // Picked against last frame's camera: the image under the mouse. A grabbed handle keeps the mouse from the camera.
    const gp::hal::input::IMouse& mouse = input.getMouse();
    const gp::math::Vector2<gp::Float32> mouseUv = m_ui.getViewportMouseUv();
    const GizmoView gizmoView =
        GizmoView::fromCamera(m_scene.camera, m_ui.getViewportPixelWidth(), m_ui.getViewportPixelHeight());
    // Checked before `m_gizmo.update()` ends the drag, so releasing a grabbed handle never re-picks.
    if (m_ui.wasViewportClicked() && !m_gizmo.isDragging() && m_engine.getResources() != nullptr)
    {
        m_ui.setSelectedEntity(
            pickEntity(m_engine.getScene().getWorld(), *m_engine.getResources(), gizmoView, mouseUv.x, mouseUv.y)
        );
    }
    m_gizmo.update(
        m_engine.getScene().getWorld(),
        getGizmoEntity(),
        gizmoView,
        mouseUv.x,
        mouseUv.y,
        m_ui.isViewportMouseOwner(),
        mouse.wasButtonJustPressed(gp::hal::input::MouseButton::Left),
        mouse.isButtonDown(gp::hal::input::MouseButton::Left)
    );

    m_scene.elapsedTime += timeStats.unscaledDeltaTime * m_scene.animationSpeed;
    m_scene.camera.updateFromInput(
        input, timeStats.unscaledDeltaTime, !isKeyboardCaptured, !isMouseCaptured && !m_gizmo.isDragging()
    );

    updateSandboxDemos(*this, timeStats, isKeyboardCaptured);
}

void EditorApplication::onRender(const gp::time::FrameTimeStats& timeStats) noexcept
{
    GP_PROFILE_SCOPE_NC_ACTIVE(
        "EditorApplication::OnRender", GP_U32_COLOR_BLUE, profiling::ProfilingControl::isZonesEnabled()
    );
    if (m_shaders.isReady() && m_engine.getResources() != nullptr)
    {
        m_shaders.compilePendingMaterialShader(m_engine.getResources()->getMaterialShaders());
    }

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
        renderer::DeferredRendererSettings& settings = m_engine.getDeferredRenderer().getRendererSettings();
        settings.renderWidth = targetWidth;
        settings.renderHeight = targetHeight;
    }
    const gp::Float32 clampedDelta = (timeStats.unscaledDeltaTime > 0.0001f && timeStats.unscaledDeltaTime < 0.1f)
                                         ? timeStats.unscaledDeltaTime
                                         : (1.0f / 60.0f);
    buildSceneView(clampedDelta);
}

ecs::Entity EditorApplication::getGizmoEntity() const noexcept
{
    // The camera entity sits at the eye, where its own gizmo would fill the view.
    const ecs::Entity selected = m_ui.getSelectedEntity();
    return (selected == m_cameraEntity) ? ecs::Entity{} : selected;
}

void EditorApplication::spawnSandboxEntities() noexcept
{
    ecs::World& world = m_engine.getScene().getWorld();
    const gp::math::Vector3<gp::Float32> worldUp{ 0.0f, 1.0f, 0.0f };

    m_cameraEntity = world.create();
    world.add(m_cameraEntity, engine::NameComponent{ gp::Name("Viewport Camera") });
    world.add(m_cameraEntity, engine::LocalTransform{});
    world.add(m_cameraEntity, engine::WorldTransform{});
    world.add(m_cameraEntity, engine::CameraComponent{});

    // The sun's -Z axis is where its light travels: away from the sun.
    const ecs::Entity sun = world.create();
    world.add(sun, engine::NameComponent{ gp::Name("Directional Sun") });
    const gp::math::Vector3<gp::Float32> toSun{ 0.40f, 0.80f, 0.45f };
    world.add(sun, engine::makeLookAtTransform(gp::math::Vector3<gp::Float32>::zero(), -toSun, worldUp));
    world.add(sun, engine::WorldTransform{});
    engine::LightComponent sunLight{};
    sunLight.type = renderer::GpuLightType::Directional;
    sunLight.intensity = 2.0f;
    world.add(sun, sunLight);

    // The second directional light is the moon: full, so opposite the sun, and below the horizon by day.
    const ecs::Entity moon = world.create();
    world.add(moon, engine::NameComponent{ gp::Name("Directional Moon") });
    world.add(moon, engine::makeLookAtTransform(gp::math::Vector3<gp::Float32>::zero(), toSun, worldUp));
    world.add(moon, engine::WorldTransform{});
    engine::LightComponent moonLight{};
    moonLight.type = renderer::GpuLightType::Directional;
    // Brighter than the real one, 400000 times dimmer than the sun, so that nights show without auto exposure.
    moonLight.intensity = 0.02f;
    world.add(moon, moonLight);

    // Warm point light, moved by `buildSceneView()` and marked by the gizmo pass.
    m_pointLightEntity = world.create();
    world.add(m_pointLightEntity, engine::NameComponent{ gp::Name("Orbiting Point Light") });
    world.add(m_pointLightEntity, engine::LocalTransform{});
    world.add(m_pointLightEntity, engine::WorldTransform{});
    engine::LightComponent pointLight{};
    pointLight.color[1] = 0.80f;
    pointLight.color[2] = 0.55f;
    pointLight.intensity = 10.0f;
    pointLight.range = kPointLightRange;
    world.add(m_pointLightEntity, pointLight);
}

void EditorApplication::buildSceneView(const gp::Float32 deltaSeconds) noexcept
{
    ecs::World& world = m_engine.getScene().getWorld();
    const ViewportCamera& camera = m_scene.camera;
    const gp::Float32 time = m_scene.elapsedTime;
    // Sandbox animation, sized to the framed scene: the cube spins, the point light orbits the home pivot.
    const gp::Float32 sceneScale = camera.homeDistance / ViewportCamera::kDefaultDistance;
    if (engine::LocalTransform* const cube = world.getMutable<engine::LocalTransform>(m_animatedEntity))
    {
        cube->transform.rotation = simd::quatFromAxisAngle(simd::vectorSet(0.0f, 1.0f, 0.0f, 0.0f), time * 0.35f);
    }
    if (engine::LocalTransform* const light = world.getMutable<engine::LocalTransform>(m_pointLightEntity))
    {
        light->transform.translation = simd::vectorSet(
            camera.homePivot.x + sceneScale * 1.5f * std::cos(time * 0.9f),
            camera.homePivot.y + sceneScale * (1.25f + 0.35f * std::sin(time * 1.4f)),
            camera.homePivot.z + sceneScale * 1.5f * std::sin(time * 0.9f),
            0.0f
        );
    }
    if (engine::LocalTransform* const eye = world.getMutable<engine::LocalTransform>(m_cameraEntity))
    {
        *eye = engine::makeLookAtTransform(
            camera.position, camera.position + camera.getForward(), gp::math::Vector3<gp::Float32>{ 0.0f, 1.0f, 0.0f }
        );
    }
    if (engine::CameraComponent* const lens = world.getMutable<engine::CameraComponent>(m_cameraEntity))
    {
        lens->verticalFovRadians =
            gp::math::clamp(camera.fovDegrees, 20.0f, 120.0f) * (gp::math::Constants<gp::Float32>::pi / 180.0f);
        lens->farPlane = camera.farPlane;
    }

    m_engine.update(deltaSeconds);

    // World bounds exist once streamed meshes have retired and transforms ran: frame them, camera follows next frame.
    if (m_shouldFrameScene && m_engine.getResources() != nullptr)
    {
        const math::Aabb bounds = m_engine.getScene().computeMeshBounds(*m_engine.getResources());
        if (!bounds.isEmpty())
        {
            m_shouldFrameScene = false;
            m_scene.camera.frame(bounds.getCenter(), bounds.getExtent().length());
            if (engine::LightComponent* const light = world.getMutable<engine::LightComponent>(m_pointLightEntity))
            {
                light->range = kPointLightRange * m_scene.camera.homeDistance / ViewportCamera::kDefaultDistance;
            }
        }
    }

    renderer::RenderView& view = m_engine.getView();
    view.isWireframe = m_scene.isWireframe;
    view.visualization = m_scene.bufferVisualization;
    view.exposureMode = m_scene.usesCameraExposure ? renderer::ExposureMode::Manual : renderer::ExposureMode::Auto;
    view.manualEV100 = renderer::computeEV100(m_scene.apertureFStop, 1.0f / m_scene.shutterSpeed, m_scene.iso);
    view.debugInspectTexture = m_scene.debugInspectTexture;
    view.debugInspectVersion = m_scene.debugInspectVersion;
    const engine::RenderInstanceLink* const selectedInstance =
        world.get<engine::RenderInstanceLink>(m_ui.getSelectedEntity());
    view.selectedInstance = (selectedInstance != nullptr) ? selectedInstance->handle : renderer::RenderInstanceHandle{};
    rendercore::toGpuColumnMajor(view.clipFromView * view.viewFromWorld, m_viewProjection);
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
        const renderer::DeferredRendererSettings& settings = m_engine.getDeferredRenderer().getRendererSettings();
        GizmoDraw handles[TransformGizmo::kMaxDraws]{};
        const gp::UInt32 handleCount = m_gizmo.buildDraws(
            m_engine.getScene().getWorld(),
            getGizmoEntity(),
            GizmoView::fromCamera(m_scene.camera, settings.renderWidth, settings.renderHeight),
            handles
        );
        m_overlay.addGizmoPass(
            builder,
            sceneTextures->sceneColor,
            sceneTextures->sceneDepth,
            m_viewProjection,
            m_engine.getRenderScene().getLights(),
            gp::ConstVectorView<GizmoDraw>(handles, handleCount)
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
    EditorApplication& application = *static_cast<EditorApplication*>(userData);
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
    m_engine.shutdown(host);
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
