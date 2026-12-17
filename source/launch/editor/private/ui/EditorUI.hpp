// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "console/ConsoleForward.hpp"
#include "console/ImGuiConsole.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "HALForward.hpp"
#include "ImGuiLayer.hpp"
#include "maths/color/Color.hpp"
#include "maths/color/LinearColor.hpp"
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "RDGForward.hpp"
#include "skinning/SkinningSceneExtension.hpp"
#include "time/TimeTypes.hpp"
#include "ui/RenderGraphPanel.hpp"
#include "ui/VirtualGeometryPanel.hpp"
#include "virtualgeometry/ClusterRayTracing.hpp"

namespace gp::rhi::resource
{

class Texture;

}   // namespace gp::rhi::resource

namespace gp::renderer
{

class GpuResourceManager;
struct ClusterDagLiveStats;
struct DeferredRendererSettings;
struct GiSceneStats;
struct GpuSceneLodStats;
struct SpatialHashStats;
struct GpuScenePayloadStats;
struct VirtualGeometryInspectData;
struct VsmPoolStats;

}   // namespace gp::renderer

namespace gp::ecs
{

class World;

}   // namespace gp::ecs

namespace gp::engine
{

struct RenderAssetStreamingStats;

}   // namespace gp::engine

namespace gp::editor
{

struct SandboxScene;

/// @brief Per-frame inputs the editor UI reads (and, for `scene` and `rendererSettings`, edits).
struct EditorUIFrame
{
    /// @brief Frame timing metrics.
    const gp::time::FrameTimeStats* timeStats{ nullptr };

    /// @brief Scene state edited by the Scene panel.
    SandboxScene* scene{ nullptr };

    /// @brief Live deferred renderer settings edited by the Scene panel (may be `nullptr`).
    gp::renderer::DeferredRendererSettings* rendererSettings{ nullptr };

    /// @brief Main window (VSync and window-mode readouts); may be `nullptr`.
    gp::hal::IWindow* mainWindow{ nullptr };

    /// @brief Display name of the active RHI backend.
    gp::StringView rhiName{};

    /// @brief Swapchain width in pixels.
    gp::UInt32 viewportWidth{ 0u };

    /// @brief Swapchain height in pixels.
    gp::UInt32 viewportHeight{ 0u };

    /// @brief Offscreen scene color target shown by the Viewport panel (SRV state), or `nullptr` before the first
    ///        offscreen frame.
    gp::rhi::resource::Texture* sceneTexture{ nullptr };

    /// @brief Last captured render graph shown by the Render Graph panel, or `nullptr` to hide it.
    const gp::rdg::RDGGraphSnapshot* renderGraph{ nullptr };

    /// @brief Live asynchronous asset streaming statistics, or `nullptr` when streaming is inactive.
    const gp::engine::RenderAssetStreamingStats* streamingStats{ nullptr };

    /// @brief Live ECS world shown in the Outliner and edited by the Details panel (may be `nullptr`).
    gp::ecs::World* world{ nullptr };

    /// @brief GPU resource manager used by Details to inspect selected mesh metadata (may be `nullptr`).
    const gp::renderer::GpuResourceManager* resources{ nullptr };

    /// @brief Live Virtualized Geometry LOD selection telemetry (may be `nullptr`).
    const gp::renderer::GpuSceneLodStats* lodStats{ nullptr };

    /// @brief Live continuous Cluster DAG GPU traversal telemetry (may be `nullptr`).
    const gp::renderer::ClusterDagLiveStats* dagStats{ nullptr };

    /// @brief Live Virtual Geometry pixel-pick and hierarchy-depth histogram readback (may be `nullptr`).
    const gp::renderer::VirtualGeometryInspectData* vgInspect{ nullptr };

    /// @brief Live Virtual Shadow Map physical page pool telemetry (may be `nullptr`).
    const gp::renderer::VsmPoolStats* vsmStats{ nullptr };

    /// @brief Live Global Illumination scene extension telemetry (may be `nullptr`).
    const gp::renderer::GiSceneStats* giStats{ nullptr };

    /// @brief Live Hierarchical Spatial Hash culling telemetry (may be `nullptr`).
    const gp::renderer::SpatialHashStats* spatialHashStats{ nullptr };

    /// @brief GPU Scene instance payload memory telemetry (may be `nullptr`).
    const gp::renderer::GpuScenePayloadStats* payloadStats{ nullptr };

    /// @brief Ray tracing virtual geometry cut telemetry.
    gp::renderer::ClusterRayTracingStats rayTracingCutStats{};

    /// @brief GPU skinning telemetry.
    gp::renderer::SkinningStats skinningStats{};
};

/// @brief Editor shell UI: Dear ImGui layer, drop-down console, menu bar, status bar, Scene and Statistics panels.
/// @note Main thread only. Every call is a no-op until `initialize()` succeeds, so the editor runs headless-safe.
class EditorUI
{
public:
    /// @brief Creates the ImGui layer (engine `Modern` theme, docking) and binds the console.
    /// @param[in] window Window hosting the UI.
    /// @param[in] consoleManager Console manager backing the drop-down console.
    /// @return True if the UI is available; false (non-fatal) when the RHI cannot host the ImGui renderer.
    [[nodiscard]] bool initialize(gp::hal::IWindow* window, gp::console::IConsoleManager& consoleManager) noexcept;

    /// @brief Releases the console and the ImGui layer (and its RHI resources).
    void shutdown() noexcept;

    /// @brief Builds this frame's UI. Call once per frame before polling capture state.
    /// @param[in] frame Frame inputs.
    void update(const EditorUIFrame& frame) noexcept;

    /// @brief Returns and clears the quit request raised by `File > Quit`.
    /// @return True if the user asked to quit since the last call.
    [[nodiscard]] bool consumeQuitRequest() noexcept;

    /// @brief Checks whether the UI is available.
    /// @return True after a successful `initialize()`.
    [[nodiscard]] bool isInitialized() const noexcept
    {
        return m_layer.isInitialized();
    }

    /// @brief Returns the ImGui layer (event forwarding and render-pass integration).
    /// @return Mutable layer reference.
    [[nodiscard]] gp::imgui::ImGuiLayer& getLayer() noexcept
    {
        return m_layer;
    }

    /// @brief Returns the ImGui layer.
    /// @return Const layer reference.
    [[nodiscard]] const gp::imgui::ImGuiLayer& getLayer() const noexcept
    {
        return m_layer;
    }

    /// @brief Returns the Viewport panel's image width in framebuffer pixels, for sizing the scene target.
    /// @return Width, or `0` while the panel is hidden or the UI is unavailable.
    [[nodiscard]] gp::UInt32 getViewportPixelWidth() const noexcept
    {
        return m_viewportPixelWidth;
    }

    /// @brief Returns the Viewport panel's image height in framebuffer pixels, for sizing the scene target.
    /// @return Height, or `0` while the panel is hidden or the UI is unavailable.
    [[nodiscard]] gp::UInt32 getViewportPixelHeight() const noexcept
    {
        return m_viewportPixelHeight;
    }

    /// @brief Checks whether the Viewport panel owns the mouse this frame: hovered, or dragged from inside it.
    /// @return True when camera mouse input should reach the scene even though ImGui wants the mouse.
    [[nodiscard]] bool isViewportMouseOwner() const noexcept
    {
        return m_isViewportMouseOwner;
    }

    /// @brief Checks whether the Viewport panel has keyboard focus (the last panel clicked).
    /// @return True when camera and shortcut keys should reach the scene even though ImGui navigation is active.
    [[nodiscard]] bool isViewportFocused() const noexcept
    {
        return m_isViewportFocused;
    }

    /// @brief Returns the mouse position across the Viewport image, `(0, 0)` top-left to `(1, 1)` bottom-right.
    /// @return Normalized position (outside `[0, 1]` when the mouse is off the image); valid while
    ///         `getViewportPixelWidth()` is non-zero.
    [[nodiscard]] gp::math::Vector2<gp::Float32> getViewportMouseUv() const noexcept
    {
        return m_viewportMouseUv;
    }

    /// @brief Returns the entity selected in the Outliner (the one the transform gizmo edits).
    /// @return Selected entity, or an invalid one.
    [[nodiscard]] gp::ecs::Entity getSelectedEntity() const noexcept
    {
        return m_selectedEntity;
    }

    /// @brief Selects an entity, as a click on its Outliner row would (e.g. after a viewport pick).
    /// @param[in] entity Entity to select, or an invalid one to clear the selection.
    void setSelectedEntity(const gp::ecs::Entity entity) noexcept
    {
        m_selectedEntity = entity;
    }

    /// @brief Checks whether the left mouse button was clicked on the Viewport image this frame.
    /// @return True on the release of a press that started in the viewport and moved less than the drag threshold
    ///         (a drag orbits the camera instead).
    [[nodiscard]] bool wasViewportClicked() const noexcept
    {
        return m_wasViewportClicked;
    }

    /// @brief Returns whether the Render Graph panel showed its contents last frame (so the graph is worth capturing).
    /// @return True if the panel is open and not a hidden tab.
    [[nodiscard]] bool isRenderGraphPanelVisible() const noexcept
    {
        return m_isRenderGraphPanelVisible;
    }

    /// @brief Returns whether the Virtual Geometry inspector panel showed its contents last frame.
    /// @return True if the panel is open and not a hidden tab.
    [[nodiscard]] bool isVirtualGeometryPanelVisible() const noexcept
    {
        return m_isVirtualGeometryPanelVisible;
    }

    /// @brief Returns whether the Virtual Geometry picker follows the viewport hover cursor automatically.
    /// @return True for live cursor picking; false for click-to-lock picking.
    [[nodiscard]] bool isVirtualGeometryFollowCursorEnabled() const noexcept
    {
        return m_virtualGeometryPanel.isFollowCursorEnabled();
    }

private:
    /// @brief Draws the Viewport panel: the offscreen scene image filling the panel, with a resolution readout.
    /// @details The image sits under a full-size invisible button, so a drag that starts in the viewport orbits the
    ///          camera and never moves or undocks the panel.
    /// @param[in] frame Frame inputs (scene texture, scene mode).
    void drawViewportPanel(const EditorUIFrame& frame) noexcept;

    /// @brief Labels the six cells of the buffer visualization overview drawn in the Viewport image.
    /// @param[in] origin Top-left corner of the viewport image, in screen space.
    /// @param[in] size Size of the viewport image.
    void drawBufferOverviewLabels(const ImVec2& origin, const ImVec2& size) noexcept;

    /// @brief Draws the main menu bar (file actions, panel toggles, right-aligned frame readout).
    /// @param[in] frame Frame inputs.
    void drawMainMenuBar(const EditorUIFrame& frame) noexcept;

    /// @brief Draws the bottom status bar (RHI, resolution, frame time).
    /// @param[in] frame Frame inputs.
    void drawStatusBar(const EditorUIFrame& frame) noexcept;

    /// @brief Draws the toolbar strip under the menu bar: animation transport (play, pause, step, stop), view mode and
    ///        camera reset, the usual play-in-editor bar layout.
    /// @param[in,out] scene Scene state driven by the toolbar.
    void drawToolbar(SandboxScene& scene) noexcept;

    /// @brief Docks every panel into the default editor layout (Scene / Statistics left, Outliner / Details right, the
    ///        Viewport panel in the central node).
    /// @note Runs once, on the first frame; afterwards the user owns the layout.
    /// @param[in] dockspaceId ID of the viewport dockspace.
    void buildDefaultDockLayout(gp::UInt32 dockspaceId) noexcept;

    /// @brief Draws the Outliner panel: searchable live ECS scene hierarchy with a type column.
    /// @param[in] frame Frame inputs (ECS world, camera for double-click focus).
    void drawOutlinerPanel(const EditorUIFrame& frame) noexcept;

    /// @brief Draws the Scene details panel (camera, rendering, virtualized geometry, path tracing, post-processing).
    /// @param[in,out] scene Scene state edited in place.
    /// @param[in,out] rendererSettings Live deferred renderer settings edited in place (may be `nullptr`).
    /// @param[in] lodStats Live Virtualized Geometry LOD telemetry (may be `nullptr`).
    /// @param[in] dagStats Live continuous Cluster DAG GPU traversal telemetry (may be `nullptr`).
    /// @param[in] resources GPU resource manager whose geometry page pool usage is shown (may be `nullptr`).
    /// @param[in] vsmStats Live Virtual Shadow Map physical page pool telemetry (may be `nullptr`).
    /// @param[in] giStats Live Global Illumination scene extension telemetry (may be `nullptr`).
    /// @param[in] spatialHashStats Live Hierarchical Spatial Hash culling telemetry (may be `nullptr`).
    /// @param[in] payloadStats GPU Scene instance payload memory telemetry (may be `nullptr`).
    void drawScenePanel(
        SandboxScene& scene,
        gp::renderer::DeferredRendererSettings* rendererSettings,
        const gp::renderer::GpuSceneLodStats* lodStats,
        const gp::renderer::ClusterDagLiveStats* dagStats,
        const gp::renderer::GpuResourceManager* resources,
        const gp::renderer::VsmPoolStats* vsmStats,
        const gp::renderer::GiSceneStats* giStats,
        const gp::renderer::SpatialHashStats* spatialHashStats,
        const gp::renderer::GpuScenePayloadStats* payloadStats
    ) noexcept;

    /// @brief Draws the Details panel for the entity currently selected in the Outliner.
    /// @param[in] frame Frame inputs (ECS world, GPU resources, camera).
    void drawDetailsPanel(const EditorUIFrame& frame) noexcept;

    /// @brief Draws frame timing, presentation controls and ImGui renderer statistics.
    /// @param[in] frame Frame inputs.
    void drawStatsPanel(const EditorUIFrame& frame) noexcept;

    /// @brief Draws live VSync and `app.TargetFps` controls.
    /// @param[in] mainWindow Main window, may be `nullptr`.
    void drawPresentationControls(gp::hal::IWindow* mainWindow) noexcept;

    /// @brief Number of frame-time samples kept for the statistics plot.
    static constexpr gp::USize kFrameTimeHistorySize = 120u;

    /// @brief Dear ImGui integration (context + HAL platform + DynamicRHI renderer).
    gp::imgui::ImGuiLayer m_layer{};

    /// @brief Drop-down CVar/command console (drawn last, above every panel).
    gp::imgui::ImGuiConsole m_console{};

    /// @brief Ring buffer of recent frame times in milliseconds.
    gp::Float32 m_frameTimeHistory[kFrameTimeHistorySize]{};

    /// @brief Next write index into `m_frameTimeHistory`.
    gp::USize m_frameTimeHistoryOffset{ 0u };

    /// @brief Accent color edited in the Scene panel; seeded from the theme at initialization.
    gp::Float32 m_accentColor[3]{};

    /// @brief Scratch UTF-8 buffer for the Scene panel text field.
    char m_noteBuffer[128]{};

    /// @brief Outliner search query (UTF-8).
    char m_outlinerQuery[64]{};

    /// @brief Currently selected ECS entity in the Outliner (`gp::ecs::Entity::invalid()` when none).
    gp::ecs::Entity m_selectedEntity{};

    /// @brief Animation speed restored by the toolbar's Play button after a pause.
    gp::Float32 m_resumeAnimationSpeed{ 1.0f };

    /// @brief Viewport image width in framebuffer pixels (`0` while hidden).
    gp::UInt32 m_viewportPixelWidth{ 0u };

    /// @brief Viewport image height in framebuffer pixels (`0` while hidden).
    gp::UInt32 m_viewportPixelHeight{ 0u };

    /// @brief Mouse position across the Viewport image, normalized to `[0, 1]` over the image.
    gp::math::Vector2<gp::Float32> m_viewportMouseUv{ 0.0f, 0.0f };

    /// @brief True while the Viewport panel is hovered or being dragged.
    bool m_isViewportMouseOwner{ false };

    /// @brief True on the frame the Viewport image was left-clicked (see `wasViewportClicked()`).
    bool m_wasViewportClicked{ false };

    /// @brief True while the Viewport panel has keyboard focus.
    bool m_isViewportFocused{ false };

    /// @brief Details panel sample: location.
    gp::math::Vector3<gp::Float32> m_detailsLocation{ 0.0f, 0.0f, 0.0f };

    /// @brief Details panel sample: rotation in degrees.
    gp::math::Vector3<gp::Float32> m_detailsRotation{ 0.0f, 0.0f, 0.0f };

    /// @brief Details panel sample: scale.
    gp::math::Vector3<gp::Float32> m_detailsScale{ 1.0f, 1.0f, 1.0f };

    /// @brief Details panel sample: UV tiling.
    gp::math::Vector2<gp::Float32> m_detailsTiling{ 1.0f, 1.0f };

    /// @brief Details panel sample: clip plane `(normal, distance)`.
    gp::math::Vector4<gp::Float32> m_detailsPlane{ 0.0f, 1.0f, 0.0f, 0.0f };

    /// @brief Details panel sample: 8-bit sRGB tint.
    gp::math::Color m_detailsTint{ 255u, 255u, 255u, 255u };

    /// @brief Details panel sample: linear HDR emissive color.
    gp::math::LinearColor m_detailsEmissive{ 0.0f, 0.0f, 0.0f, 1.0f };

    /// @brief Scene panel visibility.
    bool m_showScenePanel{ true };

    /// @brief Statistics panel visibility.
    bool m_showStatsPanel{ true };

    /// @brief Details showcase panel visibility.
    bool m_showDetailsPanel{ true };

    /// @brief Outliner panel visibility.
    bool m_showOutlinerPanel{ true };

    /// @brief Render Graph panel visibility.
    bool m_showRenderGraphPanel{ true };

    /// @brief True if the Render Graph panel's contents were drawn last frame.
    bool m_isRenderGraphPanelVisible{ false };

    /// @brief Render Graph panel state (selection, per-frame scratch).
    RenderGraphPanel m_renderGraphPanel{};

    /// @brief Virtual Geometry inspector panel visibility.
    bool m_showVirtualGeometryPanel{ false };

    /// @brief True if the Virtual Geometry inspector panel's contents were drawn last frame.
    bool m_isVirtualGeometryPanelVisible{ false };

    /// @brief Virtual Geometry inspector panel state (P3.9).
    VirtualGeometryPanel m_virtualGeometryPanel{};

    /// @brief True once the default dock layout has been applied.
    bool m_isDockLayoutBuilt{ false };

    /// @brief Dear ImGui demo window visibility.
    bool m_showImGuiDemo{ false };

    /// @brief Dear ImGui style editor visibility.
    bool m_showStyleEditor{ false };

    /// @brief Dear ImGui metrics/debugger window visibility.
    bool m_showImGuiMetrics{ false };

    /// @brief Latched `File > Quit` request.
    bool m_isQuitRequested{ false };
};

}   // namespace gp::editor
