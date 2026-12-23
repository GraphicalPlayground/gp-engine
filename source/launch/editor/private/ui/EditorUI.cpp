// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorUI.hpp"
#include "assets/RenderAssetBridge.hpp"
#include "atmosphere/AtmosphereTypes.hpp"
#include "console/ConsoleEnums.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "console/ImGuiConsoleDesc.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "EditorLog.hpp"
#include "GiPanel.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // BeginViewportSideBar(), DockBuilder*(), ImStristr().
#include "ImGuiLayerDesc.hpp"
#include "logging/LogFormatter.hpp"
#include "maths/base/Constants.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "pathtracing/PathTracerDenoiser.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "renderer/ImGuiRendererDesc.hpp"
#include "renderer/ImGuiRHIRenderer.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/NameComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/GpuScene.hpp"
#include "scene/SandboxScene.hpp"
#include "style/ImGuiDesign.hpp"
#include "style/ImGuiTheme.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "widgets/ImGuiColorWidgets.hpp"   // IWYU pragma: keep
#include "widgets/ImGuiEditorWidgets.hpp"
#include "widgets/ImGuiPropertyGrid.hpp"
#include "widgets/ImGuiVectorWidgets.hpp"
#include "window/IWindow.hpp"
#include "world/World.hpp"

namespace gp::editor
{

namespace
{

/// @brief Width of each docked side column in the default layout, authored at 100 % scale.
constexpr gp::Float32 kSideDockWidth = 340.0f;

/// @brief Height of the Render Graph strip under the viewport in the default layout, authored at 100 % scale.
constexpr gp::Float32 kBottomDockHeight = 260.0f;

/// @brief Display names of `gp::renderer::BufferVisualization`, indexed by enumerator value.
constexpr const char* kBufferVisualizationNames[] = { "Off",
                                                      "Overview",
                                                      "Lit",
                                                      "Base Color",
                                                      "World Normal",
                                                      "Scene Depth",
                                                      "Metallic / Roughness",
                                                      "Light Tiles",
                                                      "SSAO",
                                                      "Velocity",
                                                      "Bloom",
                                                      "Shadow Mask",
                                                      "Cluster ID",
                                                      "Triangle ID",
                                                      "HW vs SW Raster",
                                                      "LOD Level",
                                                      "Overdraw",
                                                      "DAG Group ID",
                                                      "Page Residency",
                                                      "Raster Bin",
                                                      "Shading Bin",
                                                      "VSM Marked Pages",
                                                      "Atmosphere" };

/// @brief Returns the display name of a buffer visualization mode.
/// @param[in] mode Visualization mode.
/// @return Static display name.
[[nodiscard]] const char* getBufferVisualizationName(const gp::renderer::BufferVisualization mode) noexcept
{
    const gp::UInt32 index = static_cast<gp::UInt32>(mode);
    return index < sizeof(kBufferVisualizationNames) / sizeof(kBufferVisualizationNames[0])
               ? kBufferVisualizationNames[index]
               : "?";
}

/// @brief Writes a label/value text row into a property grid.
/// @param[in] label Row label.
/// @param[in] value Pre-formatted value.
void propertyText(const char* const label, const char* const value) noexcept
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", label);
    ImGui::TableNextColumn();
    gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
    ImGui::TextUnformatted(value);
    gp::imgui::popThemeFont();
}

/// @brief Maps a frame time to a budget color (green within 60 Hz, amber within 30 Hz, red beyond).
/// @param[in] frameMs Frame time in milliseconds.
/// @return Status color.
[[nodiscard]] ImVec4 frameBudgetColor(const gp::Float32 frameMs) noexcept
{
    if (frameMs <= 16.7f)
    {
        return ImVec4(0.40f, 0.82f, 0.45f, 1.0f);
    }
    if (frameMs <= 33.4f)
    {
        return ImVec4(0.95f, 0.66f, 0.23f, 1.0f);
    }
    return ImVec4(0.93f, 0.33f, 0.31f, 1.0f);
}

}   // namespace

bool EditorUI::initialize(gp::hal::IWindow* const window, gp::console::IConsoleManager& consoleManager) noexcept
{
    gp::imgui::ImGuiLayerDesc uiDesc{};
    uiDesc.theme = gp::imgui::ImGuiTheme::Modern;
    uiDesc.enableDocking = true;
    uiDesc.iniFilename = nullptr;   // Demo layout is rebuilt every launch; nothing is written to the CWD.
    if (!m_layer.initialize(window, uiDesc))
    {
        GP_LOG_WARNING(LogEditor, "Dear ImGui layer failed to initialize; continuing without editor UI.");
        return false;
    }

    const ImVec4& accent = ImGui::GetStyle().Colors[ImGuiCol_CheckMark];
    m_accentColor[0] = accent.x;
    m_accentColor[1] = accent.y;
    m_accentColor[2] = accent.z;

    // Drop-down console bound to the process-wide console manager (` / ² toggles it).
    m_console.initialize(&consoleManager, gp::imgui::ImGuiConsoleDesc{});
    GP_LOG_INFO(LogEditor, "Dear ImGui {} editor UI ready.", gp::StringView(ImGui::GetVersion()));
    return true;
}

void EditorUI::shutdown() noexcept
{
    m_console.shutdown();
    m_layer.shutdown();
}

bool EditorUI::consumeQuitRequest() noexcept
{
    const bool isQuitRequested = m_isQuitRequested;
    m_isQuitRequested = false;
    return isQuitRequested;
}

void EditorUI::update(const EditorUIFrame& frame) noexcept
{
    if (!m_layer.isInitialized() || frame.timeStats == nullptr || frame.scene == nullptr)
    {
        return;
    }

    m_frameTimeHistory[m_frameTimeHistoryOffset] = frame.timeStats->unscaledDeltaTime * 1000.0f;
    m_frameTimeHistoryOffset = (m_frameTimeHistoryOffset + 1u) % kFrameTimeHistorySize;

    m_layer.beginFrame(frame.timeStats->unscaledDeltaTime);

    // Bars first: they shrink the viewport work area the dockspace then fills.
    drawMainMenuBar(frame);
    drawToolbar(*frame.scene);
    drawStatusBar(frame);

    // The scene lives in its own Viewport panel (central node), not behind a pass-through hole in the dockspace.
    const ImGuiID dockspaceId = ImGui::GetID("EditorDockSpace");
    if (!m_isDockLayoutBuilt)
    {
        buildDefaultDockLayout(dockspaceId);
        m_isDockLayoutBuilt = true;
    }
    ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport());

    drawViewportPanel(frame);
    if (m_showOutlinerPanel)
    {
        drawOutlinerPanel(frame);
    }
    if (m_showScenePanel)
    {
        drawScenePanel(
            *frame.scene,
            frame.rendererSettings,
            frame.lodStats,
            frame.dagStats,
            frame.resources,
            frame.vsmStats,
            frame.giStats,
            frame.spatialHashStats,
            frame.payloadStats
        );
    }
    if (m_showStatsPanel)
    {
        drawStatsPanel(frame);
    }
    if (m_showDetailsPanel)
    {
        drawDetailsPanel(frame);
    }
    RenderGraphInspectTarget inspectTarget{ frame.scene->debugInspectTexture, frame.scene->debugInspectVersion };
    m_isRenderGraphPanelVisible =
        m_showRenderGraphPanel && frame.renderGraph != nullptr &&
        m_renderGraphPanel.draw(*frame.renderGraph, m_showRenderGraphPanel, m_layer.getUIScale(), &inspectTarget);
    frame.scene->debugInspectTexture = inspectTarget.texture;
    frame.scene->debugInspectVersion = inspectTarget.version;
    m_isVirtualGeometryPanelVisible =
        m_showVirtualGeometryPanel && frame.vgInspect != nullptr &&
        m_virtualGeometryPanel.draw(
            *frame.vgInspect,
            m_showVirtualGeometryPanel,
            frame.scene->bufferVisualization,
            frame.rendererSettings != nullptr ? &frame.rendererSettings->enableShaderPrint : nullptr
        );
    if (m_showImGuiDemo)
    {
        ImGui::ShowDemoWindow(&m_showImGuiDemo);
    }
    if (m_showStyleEditor)
    {
        if (ImGui::Begin("Style Editor", &m_showStyleEditor))
        {
            ImGui::ShowStyleEditor();
        }
        ImGui::End();
    }
    if (m_showImGuiMetrics)
    {
        ImGui::ShowMetricsWindow(&m_showImGuiMetrics);
    }

    // Last, so the console stacks above every other panel.
    m_console.draw();

    m_layer.endFrame();
}

void EditorUI::drawMainMenuBar(const EditorUIFrame& frame) noexcept
{
    if (!ImGui::BeginMainMenuBar())
    {
        return;
    }

    // Engine badge in the accent color, in the product logo slot of the title bar.
    ImGui::StatusBadge("GP", ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
    ImGui::Spacing();

    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("Quit", "Esc"))
        {
            m_isQuitRequested = true;
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Window"))
    {
        ImGui::MenuItem("Outliner", nullptr, &m_showOutlinerPanel);
        ImGui::MenuItem("Scene", nullptr, &m_showScenePanel);
        ImGui::MenuItem("Statistics", nullptr, &m_showStatsPanel);
        ImGui::MenuItem("Details", nullptr, &m_showDetailsPanel);
        ImGui::MenuItem("Render Graph", nullptr, &m_showRenderGraphPanel);
        ImGui::MenuItem("Virtual Geometry", nullptr, &m_showVirtualGeometryPanel);
        if (ImGui::MenuItem("Console", "`", m_console.isOpen()))
        {
            m_console.toggle();
        }
        ImGui::SeparatorText("Developer");
        ImGui::MenuItem("Dear ImGui Demo", nullptr, &m_showImGuiDemo);
        ImGui::MenuItem("Style Editor", nullptr, &m_showStyleEditor);
        ImGui::MenuItem("Dear ImGui Metrics", nullptr, &m_showImGuiMetrics);
        ImGui::EndMenu();
    }

    // Right-aligned live readout.
    char readout[64]{};
    const gp::Float32 frameMs = frame.timeStats->unscaledDeltaTime * 1000.0f;
    (void)gp::log::formatTo(
        readout,
        "{:.0f} FPS  {:.2f} ms",
        static_cast<gp::Float64>(frame.timeStats->smoothedFps),
        static_cast<gp::Float64>(frameMs)
    );
    const gp::Float32 readoutWidth = ImGui::CalcTextSize(readout).x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - readoutWidth);
    gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
    ImGui::TextColored(frameBudgetColor(frameMs), "%s", readout);
    gp::imgui::popThemeFont();

    ImGui::EndMainMenuBar();
}

void EditorUI::drawStatusBar(const EditorUIFrame& frame) noexcept
{
    ImGuiViewport* const viewport = ImGui::GetMainViewport();
    const gp::Float32 height = ImGui::GetFrameHeight();
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
    if (ImGui::BeginViewportSideBar("##StatusBar", viewport, ImGuiDir_Down, height, flags))
    {
        if (ImGui::BeginMenuBar())
        {
            char rhiName[32]{};
            (void)gp::log::formatTo(rhiName, "{}", frame.rhiName);
            ImGui::StatusBadge(rhiName, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 3.0f);
            ImGui::TextDisabled("Viewport");
            ImGui::SameLine();
            ImGui::Text("%u x %u", frame.viewportWidth, frame.viewportHeight);
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 3.0f);
            ImGui::TextDisabled("Frame");
            ImGui::SameLine();
            ImGui::Text("%llu", static_cast<unsigned long long>(frame.timeStats->frameIndex));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 3.0f);
            ImGui::TextDisabled("Press ` for console");
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

void EditorUI::drawToolbar(SandboxScene& scene) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 paddingY = ImFloor(style.WindowPadding.y * 0.5f);
    const gp::Float32 height = ImGui::GetFrameHeight() + paddingY * 2.0f;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(style.WindowPadding.x, paddingY));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, style.ItemSpacing.y));
    if (ImGui::BeginViewportSideBar("##Toolbar", ImGui::GetMainViewport(), ImGuiDir_Up, height, flags))
    {
        const bool isPlaying = scene.animationSpeed > 0.0f;
        const auto pauseAnimation = [this, &scene]() -> void
        {
            if (scene.animationSpeed > 0.0f)
            {
                m_resumeAnimationSpeed = scene.animationSpeed;
                scene.animationSpeed = 0.0f;
            }
        };

        if (ImGui::ToolbarButton("##play", gp::imgui::ToolbarIcon::Play, isPlaying, "Play scene animation") &&
            !isPlaying)
        {
            scene.animationSpeed = m_resumeAnimationSpeed;
        }
        ImGui::SameLine();
        if (ImGui::ToolbarButton("##pause", gp::imgui::ToolbarIcon::Pause, !isPlaying, "Pause"))
        {
            pauseAnimation();
        }
        ImGui::SameLine();
        if (ImGui::ToolbarButton("##step", gp::imgui::ToolbarIcon::StepForward, false, "Advance one frame (1/60 s)"))
        {
            pauseAnimation();
            scene.elapsedTime += 1.0f / 60.0f;
        }
        ImGui::SameLine();
        if (ImGui::ToolbarButton("##stop", gp::imgui::ToolbarIcon::Stop, false, "Stop and rewind"))
        {
            pauseAnimation();
            scene.elapsedTime = 0.0f;
        }

        ImGui::ToolbarSeparator();
        if (ImGui::ToolbarButton("Lit", gp::imgui::ToolbarIcon::None, !scene.isWireframe, "Lit shading"))
        {
            scene.isWireframe = false;
        }
        ImGui::SameLine();
        if (ImGui::ToolbarButton("Wireframe", gp::imgui::ToolbarIcon::None, scene.isWireframe, "Wireframe (Space)"))
        {
            scene.isWireframe = true;
        }
        ImGui::SameLine();
        // Buffer visualization: what the deferred passes wrote, one buffer fullscreen or all of them in a grid.
        ImGui::SetNextItemWidth(170.0f * m_layer.getUIScale());
        if (ImGui::BeginCombo("##buffervis", getBufferVisualizationName(scene.bufferVisualization)))
        {
            for (gp::UInt32 index = 0u;
                 index < sizeof(kBufferVisualizationNames) / sizeof(kBufferVisualizationNames[0]);
                 ++index)
            {
                const gp::renderer::BufferVisualization mode = static_cast<gp::renderer::BufferVisualization>(index);
                if (ImGui::Selectable(kBufferVisualizationNames[index], mode == scene.bufferVisualization))
                {
                    scene.bufferVisualization = mode;
                    scene.debugInspectTexture = gp::Name{};
                    scene.debugInspectVersion = 0u;
                }
                if (index == 1u || index == 7u)
                {
                    ImGui::Separator();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Buffer visualization: show the deferred passes' intermediate buffers");

        ImGui::ToolbarSeparator();
        if (ImGui::ToolbarButton("Reset Camera"))
        {
            scene.camera.reset();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void EditorUI::drawViewportPanel(const EditorUIFrame& frame) noexcept
{
    m_viewportPixelWidth = 0u;
    m_viewportPixelHeight = 0u;
    m_isViewportMouseOwner = false;
    m_isViewportFocused = false;
    m_wasViewportClicked = false;

    // Edge to edge: the image is the panel's content, with no padding around the level viewport.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse;
    const bool isVisible = ImGui::Begin("Viewport", nullptr, flags);
    ImGui::PopStyleVar();
    if (!isVisible)
    {
        ImGui::End();
        return;
    }

    const ImVec2 size = ImGui::GetContentRegionAvail();
    if (size.x >= 1.0f && size.y >= 1.0f)
    {
        const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
        m_viewportPixelWidth = static_cast<gp::UInt32>(size.x * scale.x);
        m_viewportPixelHeight = static_cast<gp::UInt32>(size.y * scale.y);

        // Claims the press, so dragging inside the viewport steers the camera instead of moving the panel.
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const bool isReleased = ImGui::InvisibleButton(
            "##ViewportCanvas",
            size,
            ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle
        );
        // A button "press" is a release over it; keep only short left clicks, so LMB orbit drags never select.
        const ImGuiIO& io = ImGui::GetIO();
        m_wasViewportClicked =
            isReleased && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
            io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < io.MouseDragThreshold * io.MouseDragThreshold;
        if (ImGui::IsItemHovered() &&
            (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
        {
            ImGui::SetWindowFocus();
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        m_viewportMouseUv =
            gp::math::Vector2<gp::Float32>((mouse.x - origin.x) / size.x, (mouse.y - origin.y) / size.y);
        m_isViewportMouseOwner = ImGui::IsItemHovered() || ImGui::IsItemActive();
        m_isViewportFocused = ImGui::IsWindowFocused();

        ImDrawList* const drawList = ImGui::GetWindowDrawList();
        const ImVec2 maxCorner(origin.x + size.x, origin.y + size.y);
        if (frame.sceneTexture != nullptr)
        {
            const ImTextureID textureId =
                static_cast<ImTextureID>(gp::imgui::ImGuiRHIRenderer::toTextureId(frame.sceneTexture));
            drawList->AddImage(ImTextureRef(textureId), origin, maxCorner);
            if (frame.scene->debugInspectTexture.isNone() &&
                frame.scene->bufferVisualization == gp::renderer::BufferVisualization::Overview)
            {
                drawBufferOverviewLabels(origin, size);
            }
        }

        // Resolution and view-mode readout in the top-left corner, on a translucent plate for legibility.
        char readout[128]{};
        if (!frame.scene->debugInspectTexture.isNone())
        {
            (void)gp::log::formatTo(
                readout,
                "{} x {}  |  Inspect: {}@{}",
                m_viewportPixelWidth,
                m_viewportPixelHeight,
                frame.scene->debugInspectTexture.baseCString(),
                frame.scene->debugInspectVersion
            );
        }
        else
        {
            (void)gp::log::formatTo(
                readout,
                "{} x {}  |  {}{}{}",
                m_viewportPixelWidth,
                m_viewportPixelHeight,
                frame.scene->isWireframe ? "Wireframe" : "Lit",
                frame.scene->bufferVisualization != gp::renderer::BufferVisualization::Off ? "  |  Buffer: " : "",
                frame.scene->bufferVisualization != gp::renderer::BufferVisualization::Off
                    ? getBufferVisualizationName(frame.scene->bufferVisualization)
                    : ""
            );
        }
        const ImGuiStyle& style = ImGui::GetStyle();
        gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
        const ImVec2 textSize = ImGui::CalcTextSize(readout);
        const ImVec2 plateMin(origin.x + style.ItemSpacing.x, origin.y + style.ItemSpacing.y);
        const ImVec2 plateMax(
            plateMin.x + textSize.x + style.FramePadding.x * 2.0f, plateMin.y + textSize.y + style.FramePadding.y * 2.0f
        );
        drawList->AddRectFilled(plateMin, plateMax, IM_COL32(0, 0, 0, 150), style.FrameRounding);
        drawList->AddText(
            ImVec2(plateMin.x + style.FramePadding.x, plateMin.y + style.FramePadding.y),
            ImGui::GetColorU32(ImGuiCol_Text),
            readout
        );
        gp::imgui::popThemeFont();
    }
    ImGui::End();
}

void EditorUI::drawBufferOverviewLabels(const ImVec2& origin, const ImVec2& size) noexcept
{
    // Mirrors the cell layout of `BufferVisualization.hlsl`: 3 x 2 cells, each showing the whole render target scaled
    // to fit and centered. The render target is the viewport itself, so its aspect is the panel's.
    constexpr gp::UInt32 kColumns = 3u;
    constexpr gp::UInt32 kRows = 2u;
    const ImVec2 cellSize(size.x / static_cast<gp::Float32>(kColumns), size.y / static_cast<gp::Float32>(kRows));
    const gp::Float32 fit = ImMin(cellSize.x / size.x, cellSize.y / size.y);
    const ImVec2 contentSize(size.x * fit, size.y * fit);
    const ImGuiStyle& style = ImGui::GetStyle();
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    for (gp::UInt32 tile = 0u; tile < gp::renderer::kBufferVisualizationTileCount; ++tile)
    {
        const gp::UInt32 column = tile % kColumns;
        const gp::UInt32 row = tile / kColumns;
        const ImVec2 contentMin(
            origin.x + cellSize.x * static_cast<gp::Float32>(column) + 0.5f * (cellSize.x - contentSize.x),
            origin.y + cellSize.y * static_cast<gp::Float32>(row) + 0.5f * (cellSize.y - contentSize.y)
        );
        // Tile `i` shows the mode right after `Overview` plus `i`.
        const char* const label = getBufferVisualizationName(
            static_cast<gp::renderer::BufferVisualization>(
                static_cast<gp::UInt32>(gp::renderer::BufferVisualization::Lit) + tile
            )
        );
        const ImVec2 textSize = ImGui::CalcTextSize(label);
        const ImVec2 plateMin(contentMin.x + style.ItemSpacing.x, contentMin.y + style.ItemSpacing.y);
        const ImVec2 plateMax(
            plateMin.x + textSize.x + style.FramePadding.x * 2.0f, plateMin.y + textSize.y + style.FramePadding.y * 2.0f
        );
        drawList->AddRectFilled(plateMin, plateMax, IM_COL32(0, 0, 0, 150), style.FrameRounding);
        drawList->AddText(
            ImVec2(plateMin.x + style.FramePadding.x, plateMin.y + style.FramePadding.y),
            ImGui::GetColorU32(ImGuiCol_Text),
            label
        );
    }
}

void EditorUI::buildDefaultDockLayout(const gp::UInt32 dockspaceId) noexcept
{
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    // Required before splitting, otherwise split ratios apply to a zero-sized node.
    const ImVec2 workSize = ImGui::GetMainViewport()->WorkSize;
    ImGui::DockBuilderSetNodeSize(dockspaceId, workSize);

    // Side columns are sized in pixels, not as a share of the window: ImGui keeps side nodes at their absolute width
    // when the window grows (the central viewport absorbs it), so a ratio taken at launch size would leave thin
    // columns after maximizing. Each split ratio is relative to the node being split.
    const gp::Float32 sideWidth = kSideDockWidth * m_layer.getUIScale();
    const gp::Float32 rightRatio = ImClamp(sideWidth / ImMax(workSize.x, 1.0f), 0.15f, 0.35f);
    const gp::Float32 leftRatio = ImClamp(sideWidth / ImMax(workSize.x * (1.0f - rightRatio), 1.0f), 0.15f, 0.45f);

    ImGuiID center = dockspaceId;
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, rightRatio, nullptr, &center);
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, leftRatio, nullptr, &center);
    // The Render Graph panel wants width more than height: a strip under the viewport, sized in pixels too.
    const gp::Float32 bottomRatio =
        ImClamp(kBottomDockHeight * m_layer.getUIScale() / ImMax(workSize.y, 1.0f), 0.20f, 0.45f);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, bottomRatio, nullptr, &center);
    ImGuiID rightBottom = 0u;
    const ImGuiID rightTop = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.36f, nullptr, &rightBottom);
    ImGuiID leftBottom = 0u;
    const ImGuiID leftTop = ImGui::DockBuilderSplitNode(left, ImGuiDir_Up, 0.55f, nullptr, &leftBottom);

    ImGui::DockBuilderDockWindow("Outliner", rightTop);
    ImGui::DockBuilderDockWindow("Details", rightBottom);
    ImGui::DockBuilderDockWindow("Scene", leftTop);
    ImGui::DockBuilderDockWindow("Statistics", leftBottom);
    ImGui::DockBuilderDockWindow("Viewport", center);
    ImGui::DockBuilderDockWindow("Render Graph", bottom);

    // Each tab already carries its own close cross; the extra node-level one at the tab bar's right edge is noise.
    for (const ImGuiID nodeId: { rightTop, rightBottom, leftTop, leftBottom, center, bottom })
    {
        ImGuiDockNode* const node = ImGui::DockBuilderGetNode(nodeId);
        if (node != nullptr)
        {
            node->LocalFlags |= ImGuiDockNodeFlags_NoCloseButton;
        }
    }
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorUI::drawOutlinerPanel(const EditorUIFrame& frame) noexcept
{
    if (!ImGui::Begin("Outliner", &m_showOutlinerPanel))
    {
        ImGui::End();
        return;
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    (void)ImGui::SearchBox("##outlinerSearch", m_outlinerQuery, sizeof(m_outlinerQuery), "Search entities...");
    const bool isFiltering = m_outlinerQuery[0] != '\0';

    struct OutlinerRow
    {
        gp::ecs::Entity entity{};
        gp::ecs::Entity parent{};
        char label[64]{};
        const char* type{ "Node" };
        gp::UInt32 firstChild{ 0xFFFFFFFFu };
        gp::UInt32 nextSibling{ 0xFFFFFFFFu };
    };

    gp::Vector<OutlinerRow> rows{};
    if (frame.world != nullptr)
    {
        gp::ecs::World& world = *frame.world;
        world.query<gp::ecs::With<const gp::engine::LocalTransform>>().forEachChunk(
            [&world, &rows](gp::ecs::ChunkView& chunk) -> void
        {
            const gp::ConstVectorView<gp::ecs::Entity> entities = chunk.getEntities();
            for (gp::UInt32 i = 0u; i < chunk.getCount(); ++i)
            {
                const gp::ecs::Entity entity = entities[i];
                OutlinerRow row{};
                row.entity = entity;
                if (const gp::engine::Parent* const parentComp = world.get<gp::engine::Parent>(entity))
                {
                    row.parent = parentComp->entity;
                }

                if (world.has<gp::engine::CameraComponent>(entity))
                {
                    row.type = "Camera";
                }
                else if (const gp::engine::LightComponent* const light = world.get<gp::engine::LightComponent>(entity))
                {
                    row.type = (light->type == gp::renderer::GpuLightType::Directional) ? "Directional Light"
                               : (light->type == gp::renderer::GpuLightType::Spot)      ? "Spot Light"
                                                                                        : "Point Light";
                }
                else if (world.has<gp::engine::StaticMeshComponent>(entity))
                {
                    row.type = "Static Mesh";
                }
                else
                {
                    row.type = "Node";
                }

                if (const gp::engine::NameComponent* const nameComp = world.get<gp::engine::NameComponent>(entity);
                    nameComp != nullptr && !nameComp->name.isNone())
                {
                    (void)gp::log::formatTo(row.label, "{}", nameComp->name.baseCString());
                }
                else
                {
                    (void)gp::log::formatTo(row.label, "{} #{}", row.type, static_cast<unsigned>(entity.index));
                }
                rows.pushBack(row);
            }
        }
        );

        // Link parent -> children for hierarchical display.
        for (gp::USize i = 0u; i < rows.size(); ++i)
        {
            if (!rows[i].parent.isValid())
            {
                continue;
            }
            for (gp::USize p = 0u; p < rows.size(); ++p)
            {
                if (rows[p].entity == rows[i].parent)
                {
                    rows[i].nextSibling = rows[p].firstChild;
                    rows[p].firstChild = static_cast<gp::UInt32>(i);
                    break;
                }
            }
        }
    }

    // An empty selection is valid (a viewport click on nothing clears it); only a destroyed entity is dropped.
    if (m_selectedEntity.isValid() && (frame.world == nullptr || !frame.world->isAlive(m_selectedEntity)))
    {
        m_selectedEntity = gp::ecs::Entity{};
    }

    const auto focusEntity = [&frame](const gp::ecs::Entity entity) -> void
    {
        if (frame.world == nullptr || frame.scene == nullptr || !entity.isValid())
        {
            return;
        }
        if (const gp::engine::WorldTransform* const wt = frame.world->get<gp::engine::WorldTransform>(entity))
        {
            const gp::math::Vector3<gp::Float32> pos(
                wt->worldFromLocal(0, 3), wt->worldFromLocal(1, 3), wt->worldFromLocal(2, 3)
            );
            gp::Float32 radius = 2.0f;
            if (frame.resources != nullptr)
            {
                if (const gp::engine::StaticMeshComponent* const meshComp =
                        frame.world->get<gp::engine::StaticMeshComponent>(entity))
                {
                    const gp::renderer::GpuMesh& mesh = frame.resources->getMesh(meshComp->mesh);
                    if (mesh.layout.bounds.sphereRadius > 0.01f)
                    {
                        radius = mesh.layout.bounds.sphereRadius;
                    }
                }
            }
            frame.scene->camera.frame(pos, radius);
        }
    };

    const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                                       ImGuiTableFlags_NoSavedSettings;
    const ImVec2 tableSize(0.0f, -ImGui::GetTextLineHeightWithSpacing());
    gp::UInt32 visibleRows = 0u;
    if (ImGui::BeginTable("##outliner", 2, tableFlags, tableSize))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Item Label", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 110.0f * m_layer.getUIScale());
        ImGui::TableHeadersRow();

        const ImGuiTreeNodeFlags baseFlags =
            ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;

        if (isFiltering)
        {
            for (gp::USize i = 0u; i < rows.size(); ++i)
            {
                const OutlinerRow& row = rows[i];
                if (ImStristr(row.label, nullptr, m_outlinerQuery, nullptr) == nullptr &&
                    ImStristr(row.type, nullptr, m_outlinerQuery, nullptr) == nullptr)
                {
                    continue;
                }
                ++visibleRows;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(row.entity.index));
                const ImGuiTreeNodeFlags sel =
                    (m_selectedEntity == row.entity) ? ImGuiTreeNodeFlags_Selected : ImGuiTreeNodeFlags_None;
                ImGui::TreeNodeEx(
                    row.label, baseFlags | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | sel
                );
                if (ImGui::IsItemClicked())
                {
                    m_selectedEntity = row.entity;
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    focusEntity(row.entity);
                }
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", row.type);
            }
        }
        else
        {
            const auto drawSubtree = [&](auto&& self, const gp::USize idx) -> void
            {
                const OutlinerRow& row = rows[idx];
                ++visibleRows;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(row.entity.index));
                const bool hasChildren = (row.firstChild != 0xFFFFFFFFu);
                const ImGuiTreeNodeFlags sel =
                    (m_selectedEntity == row.entity) ? ImGuiTreeNodeFlags_Selected : ImGuiTreeNodeFlags_None;
                const ImGuiTreeNodeFlags leaf = hasChildren
                                                    ? ImGuiTreeNodeFlags_None
                                                    : (ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen);
                const bool opened = ImGui::TreeNodeEx(row.label, baseFlags | leaf | sel);
                if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                {
                    m_selectedEntity = row.entity;
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    focusEntity(row.entity);
                }
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", row.type);
                if (hasChildren && opened)
                {
                    for (gp::UInt32 child = row.firstChild; child != 0xFFFFFFFFu; child = rows[child].nextSibling)
                    {
                        self(self, child);
                    }
                    ImGui::TreePop();
                }
            };

            for (gp::USize i = 0u; i < rows.size(); ++i)
            {
                if (!rows[i].parent.isValid())
                {
                    drawSubtree(drawSubtree, i);
                }
            }
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled(
        "%u entities%s", static_cast<unsigned>(rows.size()), isFiltering ? " (filtered)" : "  |  Double-click to focus"
    );

    ImGui::End();
}

void EditorUI::drawScenePanel(
    SandboxScene& scene,
    gp::renderer::DeferredRendererSettings* const rendererSettings,
    const gp::renderer::GpuSceneLodStats* const lodStats,
    const gp::renderer::ClusterDagLiveStats* const dagStats,
    const gp::renderer::GpuResourceManager* const resources,
    const gp::renderer::VsmPoolStats* const vsmStats,
    const gp::renderer::GiSceneStats* const giStats,
    const gp::renderer::SpatialHashStats* const spatialHashStats,
    const gp::renderer::GpuScenePayloadStats* const payloadStats
) noexcept
{
    // Initial layout sizes are authored at 100 % and multiplied by the DPI-driven UI scale.
    const gp::Float32 uiScale = m_layer.getUIScale();
    ImGui::SetNextWindowPos(ImVec2(16.0f * uiScale, 48.0f * uiScale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340.0f * uiScale, 0.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Scene", &m_showScenePanel))
    {
        ImGui::End();
        return;
    }

    if (ImGui::SectionHeader("Viewport Camera") && ImGui::BeginPropertyGrid("##camera"))
    {
        ImGui::PropertyRow("Position");
        ImGui::DragVector("##camPos", scene.camera.position, 0.05f, 0.0, 0.0, "%.2f");
        ImGui::PropertyRow("Yaw");
        ImGui::SliderAngle("##yaw", &scene.camera.yaw, -360.0f, 360.0f);
        ImGui::PropertyRow("Pitch");
        ImGui::SliderAngle("##pitch", &scene.camera.pitch, -84.0f, 84.0f);
        ImGui::PropertyRow("Fly Speed");
        ImGui::SliderFloat(
            "##movespeed",
            &scene.camera.moveSpeed,
            ViewportCamera::kMinMoveSpeed,
            ViewportCamera::kMaxMoveSpeed,
            "%.2f m/s"
        );
        ImGui::PropertyRow("Orbit Dist.");
        const gp::Float32 previousDistance = scene.camera.distance;
        if (ImGui::SliderFloat(
                "##distance",
                &scene.camera.distance,
                ViewportCamera::kMinDistance,
                ViewportCamera::kMaxDistance,
                "%.2f m"
            ))
        {
            const gp::math::Vector3<gp::Float32> forward = scene.camera.getForward();
            const gp::math::Vector3<gp::Float32> pivot = scene.camera.position + forward * previousDistance;
            scene.camera.position = pivot - forward * scene.camera.distance;
        }
        ImGui::PropertyRow("FOV");
        ImGui::SliderFloat("##fov", &scene.camera.fovDegrees, 25.0f, 110.0f, "%.0f\xC2\xB0");
        ImGui::PropertyRow("");
        if (ImGui::ActionButton("Reset Camera", gp::imgui::ButtonVariant::Default, -1.0f))
        {
            scene.camera.reset();
        }
        ImGui::EndPropertyGrid();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("RMB+Drag: Look | RMB+WASD/QE: Fly | MMB: Pan | LMB: Orbit | F: Reset");
        ImGui::PopTextWrapPos();
    }

    if (ImGui::SectionHeader("Rendering") && ImGui::BeginPropertyGrid("##render"))
    {
        ImGui::PropertyRow("Wireframe");
        ImGui::AnimatedCheckbox("##wireframe", &scene.isWireframe);
        ImGui::SameLine();
        ImGui::TextDisabled("Space");
        ImGui::PropertyRow("Anim. Speed");
        ImGui::SliderFloat("##speed", &scene.animationSpeed, 0.0f, 4.0f, "%.2fx");
        if (rendererSettings != nullptr)
        {
            ImGui::PropertyRow("TAA");
            ImGui::ToggleSwitch("##taa", &rendererSettings->enableTAA);
            ImGui::PropertyRow("GPU Culling");
            ImGui::ToggleSwitch("##gpucull", &rendererSettings->enableGPUCulling);
            ImGui::PropertyRow("Hi-Z Occlusion");
            ImGui::ToggleSwitch("##hzbocclusion", &rendererSettings->enableHZBOcclusion);
        }
        ImGui::EndPropertyGrid();
    }

    if (rendererSettings != nullptr)
    {
        if (ImGui::SectionHeader("Virtualized Geometry (Clusters)"))
        {
            // One-click visualization bar for inspecting clusters, triangles, LOD levels, and HW/SW split.
            const auto vizBtn = [&scene](const char* const label, const gp::renderer::BufferVisualization mode) -> void
            {
                const bool active = (scene.bufferVisualization == mode);
                if (active)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
                }
                if (ImGui::SmallButton(label))
                {
                    scene.bufferVisualization = mode;
                    scene.debugInspectTexture = gp::Name{};
                    scene.debugInspectVersion = 0u;
                }
                if (active)
                {
                    ImGui::PopStyleColor();
                }
            };
            vizBtn("Lit", gp::renderer::BufferVisualization::Off);
            ImGui::SameLine();
            vizBtn("Clusters", gp::renderer::BufferVisualization::ClusterID);
            ImGui::SameLine();
            vizBtn("Tris", gp::renderer::BufferVisualization::TriangleID);
            ImGui::SameLine();
            vizBtn("LOD", gp::renderer::BufferVisualization::LodLevel);
            ImGui::SameLine();
            vizBtn("HW/SW", gp::renderer::BufferVisualization::RasterizerPath);

            if (ImGui::BeginPropertyGrid("##virtualGeometry"))
            {
                ImGui::PropertyRow("Cluster Raster");
                ImGui::ToggleSwitch("##clusterraster", &rendererSettings->enableClusterRasterization);
                ImGui::PropertyRow("Continuous Cluster DAG");
                ImGui::ToggleSwitch("##clusterdag", &rendererSettings->useClusterDag);
                ImGui::PropertyRow("Max Pixels Per Edge");
                ImGui::SliderFloat(
                    "##dagmaxpx", &rendererSettings->clusterDagMaxPixelsPerEdge, 0.25f, 16.0f, "%.2f px"
                );
                ImGui::PropertyRow("Visibility Buffer");
                ImGui::ToggleSwitch("##visbuffer", &rendererSettings->useVisibilityBuffer);
                ImGui::PropertyRow("SW Micropolygon");
                ImGui::ToggleSwitch("##swraster", &rendererSettings->enableSwRaster);
                ImGui::PropertyRow("Mesh Shaders");
                ImGui::ToggleSwitch("##meshshaders", &rendererSettings->useClusterMeshShaders);
                ImGui::PropertyRow("Distance LOD");
                ImGui::ToggleSwitch("##clusterlod", &rendererSettings->enableClusterLod);
                ImGui::PropertyRow("LOD Error");
                ImGui::SliderFloat("##loderr", &rendererSettings->lodErrorThresholdPx, 0.25f, 32.0f, "%.2f px");
                ImGui::PropertyRow("Force LOD");
                const char* const forceFmt = (rendererSettings->forcedClusterLod < 0) ? "Auto" : "LOD %d";
                ImGui::SliderInt("##forcelod", &rendererSettings->forcedClusterLod, -1, 3, forceFmt);
                ImGui::PropertyRow("Freeze Culling");
                ImGui::ToggleSwitch("##freezecull", &rendererSettings->freezeCulling);
                ImGui::PropertyRow("Frustum Cull");
                ImGui::ToggleSwitch("##cfrustum", &rendererSettings->enableClusterFrustumCull);
                ImGui::PropertyRow("Cone Backface");
                ImGui::ToggleSwitch("##ccone", &rendererSettings->enableClusterConeCull);
                ImGui::PropertyRow("Subpixel Cull");
                ImGui::ToggleSwitch("##csubpx", &rendererSettings->enableClusterSubpixelCull);
                ImGui::EndPropertyGrid();
            }

            // Per-instance LOD counts describe the discrete LOD path; the DAG cut replaces it and reports below.
            const bool isDagActive = dagStats != nullptr && dagStats->isActive;
            if (lodStats != nullptr && lodStats->instanceCount > 0u && !isDagActive)
            {
                const gp::Float32 triSaved =
                    (lodStats->lod0TriangleCount > 0u)
                        ? 100.0f * (1.0f - static_cast<gp::Float32>(lodStats->activeTriangleCount) /
                                               static_cast<gp::Float32>(lodStats->lod0TriangleCount))
                        : 0.0f;
                gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
                ImGui::TextDisabled(
                    "LODs: [0:%u  1:%u  2:%u  3+:%u]",
                    lodStats->instancesPerLod[0],
                    lodStats->instancesPerLod[1],
                    lodStats->instancesPerLod[2],
                    lodStats->instancesPerLod[3]
                );
                ImGui::TextDisabled("Meshlets: %u / %u", lodStats->activeMeshletCount, lodStats->lod0MeshletCount);
                ImGui::TextDisabled(
                    "Tris: %u / %u (-%.0f%%)",
                    lodStats->activeTriangleCount,
                    lodStats->lod0TriangleCount,
                    static_cast<gp::Float64>(triSaved)
                );
                gp::imgui::popThemeFont();
            }

            if (dagStats != nullptr && dagStats->isActive)
            {
                const gp::renderer::ClusterDagLiveStats& dag = *dagStats;
                gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
                ImGui::TextDisabled(
                    "DAG Nodes: visited %u  pruned %u", dag.traverse.nodesVisited, dag.traverse.nodesPrunedByError
                );
                ImGui::TextDisabled(
                    "DAG Clusters: %u (HW %u / SW %u)", dag.traverse.clustersSelected, dag.hwClusters, dag.swClusters
                );
                ImGui::TextDisabled("DAG Visible Tris: %u", dag.traverse.visibleTriangles);
                ImGui::TextDisabled(
                    "DAG Page Requests: %u  dedup %u  overflow %u",
                    dag.traverse.pageRequests,
                    dag.traverse.pageDedupHits,
                    dag.traverse.pageRingOverflows
                );
                // Overflow is never silent: a spilled queue coarsens LOD, a full visible list drops clusters.
                const ImVec4 overflowColor(0.93f, 0.33f, 0.31f, 1.0f);
                if (dag.traverse.nodeQueueWriteTotal > dag.traverse.nodeQueueStored)
                {
                    ImGui::TextColored(
                        overflowColor,
                        "DAG Queue Overflow: written %u  stored %u",
                        dag.traverse.nodeQueueWriteTotal,
                        dag.traverse.nodeQueueStored
                    );
                }
                else
                {
                    ImGui::TextDisabled("DAG Queue: %u nodes", dag.traverse.nodeQueueStored);
                }
                if (dag.traverse.visibleClustersDropped != 0u)
                {
                    ImGui::TextColored(
                        overflowColor, "DAG Visible Clusters Dropped: %u", dag.traverse.visibleClustersDropped
                    );
                }
                if (resources != nullptr && resources->getPagePool().isValid())
                {
                    // A full pool is the steady state of an LRU cache. Only a pool whose every slot is pinned cannot
                    // evict, so finer pages never land and the cut stays on the resident coarse LODs.
                    const gp::renderer::PagePoolStats pool = resources->getPagePool().getStats();
                    const bool isPoolStarved = pool.pinnedPhysicalPages >= pool.maxPhysicalPages;
                    const ImVec4 poolColor =
                        isPoolStarved ? overflowColor : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
                    ImGui::TextColored(
                        poolColor,
                        "Page Pool: %u / %u slots (pinned %u, evictions %u)",
                        pool.usedPhysicalPages,
                        pool.maxPhysicalPages,
                        pool.pinnedPhysicalPages,
                        pool.evictionCount
                    );
                }
                gp::imgui::popThemeFont();
            }
        }

        if (ImGui::SectionHeader("Path Tracing & ReSTIR") && ImGui::BeginPropertyGrid("##pathtracing"))
        {
            ImGui::PropertyRow("Path Tracing (RT)");
            ImGui::ToggleSwitch("##pathtracing", &rendererSettings->enablePathTracing);
            int bounces = static_cast<int>(rendererSettings->pathTracingMaxBounces);
            ImGui::PropertyRow("Max Bounces");
            if (ImGui::SliderInt("##ptbounces", &bounces, 1, 6))
            {
                rendererSettings->pathTracingMaxBounces = static_cast<gp::UInt32>(bounces);
            }
            int spp = static_cast<int>(rendererSettings->pathTracingSpp);
            ImGui::PropertyRow("Samples / Pixel");
            if (ImGui::SliderInt("##ptspp", &spp, 1, 8))
            {
                rendererSettings->pathTracingSpp = static_cast<gp::UInt32>(spp);
            }
            ImGui::PropertyRow("ReSTIR (RIS)");
            ImGui::ToggleSwitch("##restir", &rendererSettings->enableRestir);
            ImGui::PropertyRow("SVGF Denoiser");
            ImGui::ToggleSwitch("##denoiser", &rendererSettings->enableDenoiser);
            ImGui::PropertyRow("Reference Mode");
            if (ImGui::ToggleSwitch("##refmode", &rendererSettings->pathTracingReferenceMode))
            {
                gp::renderer::setPathTracingReferenceMode(rendererSettings->pathTracingReferenceMode);
            }
            ImGui::PropertyRow("Debug First Bounce");
            ImGui::ToggleSwitch("##ptdebugbounce", &rendererSettings->pathTracingDebugBounce);
            ImGui::PropertyRow("Debug Raw Indirect");
            ImGui::ToggleSwitch("##ptdebugindirect", &rendererSettings->pathTracingDebugIndirect);
            ImGui::EndPropertyGrid();
        }

        // Same data as gp-cli `materials`: one row per deduplicated material shader (P8.1).
        if (resources != nullptr && ImGui::SectionHeader("Compiled Materials"))
        {
            const gp::renderer::MaterialShaderManager& shaders = resources->getMaterialShaders();
            const auto getStateName = [](const gp::renderer::MaterialShaderState state) -> const char*
            {
                return (state == gp::renderer::MaterialShaderState::Ready)    ? "ready"
                       : (state == gp::renderer::MaterialShaderState::Failed) ? "FAILED"
                                                                              : "pending";
            };
            for (gp::renderer::MaterialShaderId id = 1u; id <= shaders.getShaderCount(); ++id)
            {
                const gp::renderer::MaterialShaderDesc* const desc = shaders.getDesc(id);
                ImGui::Text(
                    "#%u  %016llx  %s%s",
                    static_cast<unsigned>(id),
                    static_cast<unsigned long long>(desc->key.shaderHash),
                    getStateName(shaders.getState(id)),
                    gp::renderer::needsCompiledRaster(desc->key) ? "  (raster bin)" : ""
                );
            }
            if (shaders.getShaderCount() == 0u)
            {
                ImGui::TextDisabled("No compiled material shaders.");
            }
            else
            {
                ImGui::Text(
                    "Switch (ray hits, surface cards)  %s  %u cases",
                    getStateName(shaders.getSwitchState()),
                    static_cast<unsigned>(shaders.getReadyCount())
                );
            }
        }

        drawGiSection(rendererSettings, giStats);

        if (ImGui::SectionHeader("Spatial Hash Culling"))
        {
            bool spatialHashEnabled = gp::renderer::isSpatialHashCullingEnabled();
            if (ImGui::BeginPropertyGrid("##spatialhash"))
            {
                ImGui::PropertyRow("Enable Spatial Hash");
                if (ImGui::ToggleSwitch("##spatialhashenable", &spatialHashEnabled))
                {
                    gp::renderer::setSpatialHashCullingEnabled(spatialHashEnabled);
                }
                ImGui::EndPropertyGrid();
            }
            if (spatialHashStats != nullptr)
            {
                gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
                if (spatialHashStats->isEnabled)
                {
                    ImGui::TextDisabled(
                        "Blocks: %u  Cells: %u  Chunks: %uS / %uD",
                        spatialHashStats->activeBlockCount,
                        spatialHashStats->activeCellCount,
                        spatialHashStats->staticChunkCount,
                        spatialHashStats->dynamicChunkCount
                    );
                    ImGui::TextDisabled(
                        "Instances: %u (hashed %u, unhashed %u)",
                        spatialHashStats->totalInstances,
                        spatialHashStats->hashedInstances,
                        spatialHashStats->unhashedInstances
                    );
                    ImGui::TextDisabled(
                        "Updates: %u  Rebuilds: %u  VSM Skipped: %u",
                        spatialHashStats->lastIncrementalUpdates,
                        spatialHashStats->lastFullRebuilds,
                        spatialHashStats->lastQueryVsmPagesSkipped
                    );
                }
                else
                {
                    ImGui::TextDisabled("Spatial Hash: disabled (flat culling)");
                }
                gp::imgui::popThemeFont();
            }
            if (payloadStats != nullptr)
            {
                gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
                ImGui::TextDisabled(
                    "Payload: %s  committed %.2f / reserved %.2f MiB",
                    payloadStats->isSparse ? "sparse" : "grow-by-copy",
                    static_cast<gp::Float64>(payloadStats->committedBytes) / (1024.0 * 1024.0),
                    static_cast<gp::Float64>(payloadStats->reservedBytes) / (1024.0 * 1024.0)
                );
                ImGui::TextDisabled(
                    "Payload: live %u B  extent %u B  frag %.1f%%  defrag %u B",
                    payloadStats->allocatedBytes,
                    payloadStats->usedExtentBytes,
                    static_cast<gp::Float64>(payloadStats->fragmentation) * 100.0,
                    payloadStats->lastDefragMovedBytes
                );
                gp::imgui::popThemeFont();
            }
        }

        if (ImGui::SectionHeader("Atmosphere") && ImGui::BeginPropertyGrid("##atmospheregrid"))
        {
            gp::rendercore::AtmosphereMediumParams& medium = rendererSettings->atmosphereMedium;
            constexpr gp::rendercore::AtmosphereMediumParams kEarth{};
            // Densities scale every channel of the Earth's coefficients, which keeps their hue.
            gp::Float32 airDensity = medium.rayleighScattering[0] / kEarth.rayleighScattering[0];
            gp::Float32 hazeDensity = medium.mieScattering[0] / kEarth.mieScattering[0];
            gp::Float32 ozoneDensity = medium.ozoneAbsorption[0] / kEarth.ozoneAbsorption[0];
            bool hasDensityChanged = false;

            ImGui::PropertyRow("Enabled");
            ImGui::ToggleSwitch("##atmosphere", &rendererSettings->enableAtmosphere);
            ImGui::PropertyRow("Air Density");
            hasDensityChanged |=
                ImGui::SliderFloat("##airdensity", &airDensity, 0.0f, 5.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PropertyRow("Haze Density");
            hasDensityChanged |=
                ImGui::SliderFloat("##hazedensity", &hazeDensity, 0.0f, 20.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PropertyRow("Haze Height");
            ImGui::SliderFloat(
                "##hazeheight", &medium.mieScaleHeight, 0.1f, 10.0f, "%.2f km", ImGuiSliderFlags_AlwaysClamp
            );
            ImGui::PropertyRow("Haze Sun Glow");
            ImGui::SliderFloat("##hazeglow", &medium.miePhaseG, 0.0f, 0.95f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PropertyRow("Ozone Density");
            hasDensityChanged |=
                ImGui::SliderFloat("##ozonedensity", &ozoneDensity, 0.0f, 5.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PropertyRow("Ground Color");
            ImGui::ColorEdit3("##groundalbedo", medium.groundAlbedo, ImGuiColorEditFlags_Float);
            if (hasDensityChanged)
            {
                for (gp::UInt32 c = 0u; c < 3u; ++c)
                {
                    medium.rayleighScattering[c] = kEarth.rayleighScattering[c] * airDensity;
                    medium.mieScattering[c] = kEarth.mieScattering[c] * hazeDensity;
                    medium.mieAbsorption[c] = kEarth.mieAbsorption[c] * hazeDensity;
                    medium.ozoneAbsorption[c] = kEarth.ozoneAbsorption[c] * ozoneDensity;
                }
            }
            ImGui::PropertyRow("Medium");
            if (ImGui::Button("Reset to Earth"))
            {
                medium = kEarth;
            }
            ImGui::EndPropertyGrid();
        }

        if (ImGui::SectionHeader("Shadows & AO"))
        {
            if (ImGui::BeginPropertyGrid("##shadowsao"))
            {
                ImGui::PropertyRow("Shadows (CSM)");
                ImGui::ToggleSwitch("##shadows", &rendererSettings->enableShadows);
                ImGui::PropertyRow("Shadow Dist.");
                ImGui::SliderFloat("##shadowdist", &rendererSettings->shadowMaxDistance, 5.0f, 100.0f, "%.1f m");
                ImGui::PropertyRow("Virtual Shadow Maps");
                ImGui::ToggleSwitch("##vsm", &rendererSettings->enableVirtualShadowMaps);

                ImGui::PropertyRow("Bent-Normal AO");
                ImGui::ToggleSwitch("##ssao", &rendererSettings->enableSSAO);
                ImGui::PropertyRow("AO Radius");
                ImGui::SliderFloat("##ssaoradius", &rendererSettings->ssaoRadius, 0.1f, 2.0f, "%.2f m");
                ImGui::PropertyRow("AO Intensity");
                ImGui::SliderFloat("##ssaointensity", &rendererSettings->ssaoIntensity, 0.0f, 3.0f, "%.2f");
                ImGui::EndPropertyGrid();
            }

            if (vsmStats != nullptr)
            {
                gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
                if (vsmStats->isEnabled)
                {
                    const gp::Float64 vramMib = static_cast<gp::Float64>(vsmStats->vramBytes) / (1024.0 * 1024.0);
                    ImGui::TextDisabled(
                        "VSM Pool: %u / %u pages (free %u, maps %u/%u)",
                        vsmStats->allocatedPhysicalPages,
                        vsmStats->maxPhysicalPages,
                        vsmStats->freePhysicalPages,
                        vsmStats->virtualMapCount,
                        vsmStats->maxVirtualMaps
                    );
                    ImGui::TextDisabled(
                        "VSM Atlas: %ux%ux%u (%.1f MiB)",
                        vsmStats->atlasWidth,
                        vsmStats->atlasHeight,
                        vsmStats->arraySliceCount,
                        vramMib
                    );
                    ImGui::TextDisabled(
                        "VSM Frame: marked %u  hits %u  dirty %u  evict %u  skipped %llu",
                        vsmStats->markedPagesThisFrame,
                        vsmStats->cachedHitsThisFrame,
                        vsmStats->dirtyPagesThisFrame,
                        vsmStats->evictionsThisFrame,
                        static_cast<unsigned long long>(vsmStats->totalCachedRedrawsSkipped)
                    );
                }
                else
                {
                    ImGui::TextDisabled("VSM Pool: disabled (CSM default)");
                }
                gp::imgui::popThemeFont();
            }
        }

        if (ImGui::SectionHeader("Bloom & Exposure") && ImGui::BeginPropertyGrid("##postfx"))
        {
            ImGui::PropertyRow("Bloom");
            ImGui::ToggleSwitch("##bloom", &rendererSettings->enableBloom);
            ImGui::PropertyRow("Intensity");
            ImGui::SliderFloat("##bloomintensity", &rendererSettings->bloomIntensity, 0.0f, 0.5f, "%.3f");
            ImGui::PropertyRow("Lens Glare (FFT)");
            ImGui::ToggleSwitch("##fftbloom", &rendererSettings->enableFftBloom);

            ImGui::PropertyRow("Auto-Exposure");
            ImGui::ToggleSwitch("##autoexposure", &rendererSettings->enableAutoExposure);
            ImGui::PropertyRow("Adapt Speed");
            ImGui::SliderFloat("##adaptspeed", &rendererSettings->autoExposureSpeed, 0.2f, 10.0f, "%.1f");
            ImGui::PropertyRow("Exposure Bias");
            ImGui::SliderFloat("##exposure", &rendererSettings->exposure, 0.1f, 4.0f, "%.2f");
            ImGui::PropertyRow("Camera Exposure");
            ImGui::ToggleSwitch("##cameraexposure", &scene.usesCameraExposure);
            if (scene.usesCameraExposure)
            {
                ImGui::PropertyRow("Aperture");
                ImGui::SliderFloat("##aperture", &scene.apertureFStop, 1.0f, 22.0f, "f/%.1f");
                ImGui::PropertyRow("Shutter");
                ImGui::SliderFloat(
                    "##shutter", &scene.shutterSpeed, 1.0f, 8000.0f, "1/%.0f s", ImGuiSliderFlags_Logarithmic
                );
                ImGui::PropertyRow("ISO");
                ImGui::SliderFloat("##iso", &scene.iso, 50.0f, 25600.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            }

            ImGui::PropertyRow("Local Exposure");
            ImGui::ToggleSwitch("##localexposure", &rendererSettings->enableLocalExposure);
            ImGui::PropertyRow("Highlight Contrast");
            ImGui::SliderFloat("##localhighlights", &rendererSettings->localExposureHighlights, 0.3f, 1.0f, "%.2f");
            ImGui::PropertyRow("Shadow Contrast");
            ImGui::SliderFloat("##localshadows", &rendererSettings->localExposureShadows, 0.3f, 1.0f, "%.2f");

            ImGui::PropertyRow("Temperature");
            ImGui::SliderFloat("##temperature", &rendererSettings->colorTemperature, 2000.0f, 12000.0f, "%.0f K");
            ImGui::PropertyRow("Tint");
            ImGui::SliderFloat("##tint", &rendererSettings->colorTint, -1.0f, 1.0f, "%.2f");
            ImGui::PropertyRow("Saturation");
            ImGui::SliderFloat("##saturation", &rendererSettings->colorSaturation, 0.0f, 2.0f, "%.2f");
            ImGui::PropertyRow("Contrast");
            ImGui::SliderFloat("##contrast", &rendererSettings->colorContrast, 0.5f, 1.5f, "%.2f");
            ImGui::PropertyRow("Neutral Tone Curve");
            ImGui::ToggleSwitch("##neutraltonecurve", &rendererSettings->useNeutralToneCurve);
            ImGui::PropertyRow("HDR Paper White");
            ImGui::SliderFloat("##paperwhite", &rendererSettings->displayPaperWhiteNits, 80.0f, 500.0f, "%.0f nits");
            ImGui::PropertyRow("HDR Peak");
            ImGui::SliderFloat("##peaknits", &rendererSettings->displayPeakNits, 400.0f, 4000.0f, "%.0f nits");

            ImGui::PropertyRow("");
            if (ImGui::ActionButton("Reset Defaults", gp::imgui::ButtonVariant::Default, -1.0f))
            {
                const gp::UInt32 savedWidth = rendererSettings->renderWidth;
                const gp::UInt32 savedHeight = rendererSettings->renderHeight;
                const gp::renderer::DeferredRendererShaders savedShaders = rendererSettings->shaders;
                *rendererSettings = gp::renderer::DeferredRendererSettings{};
                rendererSettings->renderWidth = savedWidth;
                rendererSettings->renderHeight = savedHeight;
                rendererSettings->shaders = savedShaders;
            }
            ImGui::EndPropertyGrid();
        }
    }

    if (ImGui::SectionHeader("Appearance", false) && ImGui::BeginPropertyGrid("##theme"))
    {
        ImGui::PropertyRow("Accent");
        if (ImGui::ColorEdit3("##accent", m_accentColor, ImGuiColorEditFlags_NoInputs))
        {
            gp::imgui::applyAccentColor(
                ImVec4(m_accentColor[0], m_accentColor[1], m_accentColor[2], 1.0f), ImGui::GetStyle()
            );
        }
        ImGui::PropertyRow("Note");
        ImGui::InputTextWithHint("##note", "Esc/Q/Space stay inside ImGui", m_noteBuffer, sizeof(m_noteBuffer));
        ImGui::EndPropertyGrid();
    }

    ImGui::End();
}

void EditorUI::drawDetailsPanel(const EditorUIFrame& frame) noexcept
{
    static constexpr gp::math::Vector3<gp::Float32> kDefaultLocation{ 0.0f, 0.0f, 0.0f };
    static constexpr gp::math::Vector3<gp::Float32> kDefaultScale{ 1.0f, 1.0f, 1.0f };

    const gp::Float32 uiScale = m_layer.getUIScale();
    ImGui::SetNextWindowSize(ImVec2(380.0f * uiScale, 0.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Details", &m_showDetailsPanel))
    {
        ImGui::End();
        return;
    }

    if (frame.world == nullptr || !m_selectedEntity.isValid() || !frame.world->isAlive(m_selectedEntity))
    {
        ImGui::TextDisabled("Select an entity in the Outliner to inspect or edit it.");
        ImGui::End();
        return;
    }

    gp::ecs::World& world = *frame.world;
    const gp::ecs::Entity entity = m_selectedEntity;
    if (const gp::engine::NameComponent* const nameComp = world.get<gp::engine::NameComponent>(entity);
        nameComp != nullptr && !nameComp->name.isNone())
    {
        ImGui::TextUnformatted(nameComp->name.baseCString());
    }
    else
    {
        ImGui::Text("Entity #%u", static_cast<unsigned>(entity.index));
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(ID %u)", static_cast<unsigned>(entity.index));

    if (const gp::engine::LocalTransform* const localRead = world.get<gp::engine::LocalTransform>(entity))
    {
        if (ImGui::SectionHeader("Transform") && ImGui::BeginPropertyGrid("##transform"))
        {
            gp::math::Vector3<gp::Float32> location{ gp::simd::vectorGetX(localRead->transform.translation),
                                                     gp::simd::vectorGetY(localRead->transform.translation),
                                                     gp::simd::vectorGetZ(localRead->transform.translation) };
            gp::math::Vector3<gp::Float32> scale{ gp::simd::vectorGetX(localRead->transform.scale),
                                                  gp::simd::vectorGetY(localRead->transform.scale),
                                                  gp::simd::vectorGetZ(localRead->transform.scale) };

            ImGui::PropertyRow("Location");
            if (ImGui::DragVector("##location", location, 0.05f, 0.0, 0.0, "%.2f", 0, &kDefaultLocation))
            {
                if (gp::engine::LocalTransform* const localWrite = world.getMutable<gp::engine::LocalTransform>(entity))
                {
                    localWrite->transform.translation = gp::simd::vectorSet(location.x, location.y, location.z, 0.0f);
                }
            }
            ImGui::PropertyRow("Scale");
            if (ImGui::DragVector("##scale", scale, 0.01f, 0.001, 1000.0, "%.2f", 0, &kDefaultScale))
            {
                if (gp::engine::LocalTransform* const localWrite = world.getMutable<gp::engine::LocalTransform>(entity))
                {
                    localWrite->transform.scale = gp::simd::vectorSet(scale.x, scale.y, scale.z, 0.0f);
                }
            }
            ImGui::EndPropertyGrid();
        }
    }

    if (const gp::engine::LightComponent* const lightRead = world.get<gp::engine::LightComponent>(entity))
    {
        if (ImGui::SectionHeader("Light") && ImGui::BeginPropertyGrid("##light"))
        {
            gp::Float32 color[3]{ lightRead->color[0], lightRead->color[1], lightRead->color[2] };
            gp::Float32 intensity = lightRead->intensity;
            gp::Float32 range = lightRead->range;
            bool changed = false;

            ImGui::PropertyRow("Color");
            changed |= ImGui::ColorEdit3("##lightColor", color);
            // Moonlight to sunlight is six decades: the drag has to be logarithmic.
            const bool isDirectional = lightRead->type == gp::renderer::GpuLightType::Directional;
            ImGui::PropertyRow("Intensity");
            changed |= ImGui::DragFloat(
                "##lightIntensity",
                &intensity,
                1.0f,
                0.0f,
                200000.0f,
                isDirectional ? "%.2f lx" : "%.2f cd",
                ImGuiSliderFlags_Logarithmic
            );
            if (isDirectional)
            {
                if (const gp::engine::LocalTransform* const localRead = world.get<gp::engine::LocalTransform>(entity))
                {
                    gp::engine::SkyAngles angles = gp::engine::getSkyAngles(*localRead);
                    bool hasMoved = false;
                    ImGui::PropertyRow("Elevation");
                    hasMoved |= ImGui::SliderFloat(
                        "##lightElevation", &angles.elevation, -90.0f, 90.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp
                    );
                    ImGui::PropertyRow("Azimuth");
                    hasMoved |= ImGui::SliderFloat(
                        "##lightAzimuth", &angles.azimuth, -180.0f, 180.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp
                    );
                    if (hasMoved)
                    {
                        if (gp::engine::LocalTransform* const localWrite =
                                world.getMutable<gp::engine::LocalTransform>(entity))
                        {
                            gp::engine::setSkyAngles(*localWrite, angles);
                        }
                    }
                }
            }
            else
            {
                ImGui::PropertyRow("Range");
                changed |= ImGui::DragFloat("##lightRange", &range, 0.1f, 0.1f, 500.0f, "%.2f m");
            }
            if (changed)
            {
                if (gp::engine::LightComponent* const lightWrite = world.getMutable<gp::engine::LightComponent>(entity))
                {
                    lightWrite->color[0] = color[0];
                    lightWrite->color[1] = color[1];
                    lightWrite->color[2] = color[2];
                    lightWrite->intensity = intensity;
                    lightWrite->range = range;
                }
            }
            ImGui::EndPropertyGrid();
        }
    }

    if (const gp::engine::StaticMeshComponent* const meshComp = world.get<gp::engine::StaticMeshComponent>(entity))
    {
        if (ImGui::SectionHeader("Static Mesh") && ImGui::BeginPropertyGrid("##mesh"))
        {
            if (frame.resources != nullptr && meshComp->mesh.isValid())
            {
                const gp::renderer::GpuMesh& mesh = frame.resources->getMesh(meshComp->mesh);
                char buf[64]{};
                (void)gp::log::formatTo(buf, "{}", static_cast<unsigned>(mesh.lods.size()));
                propertyText("LOD Count", buf);
                (void)gp::log::formatTo(buf, "{}", static_cast<unsigned>(mesh.layout.sectionCount));
                propertyText("Sections", buf);
                (void)gp::log::formatTo(buf, "{}", static_cast<unsigned>(mesh.layout.vertexCount));
                propertyText("Vertices (all LODs)", buf);
                (void)gp::log::formatTo(buf, "{}", static_cast<unsigned>(mesh.layout.indexCount / 3u));
                propertyText("Triangles (all LODs)", buf);
                (void)gp::log::formatTo(buf, "{}", static_cast<unsigned>(mesh.layout.meshletCount));
                propertyText("Meshlets (all LODs)", buf);
                (void)gp::log::formatTo(buf, "{:.2f} m", static_cast<double>(mesh.layout.bounds.sphereRadius));
                propertyText("Bounds Radius", buf);
            }
            else
            {
                propertyText("Status", "Streaming / Unloaded");
            }
            ImGui::EndPropertyGrid();
        }
    }

    if (const gp::engine::CameraComponent* const camRead = world.get<gp::engine::CameraComponent>(entity))
    {
        if (ImGui::SectionHeader("Camera") && ImGui::BeginPropertyGrid("##camcomp"))
        {
            gp::Float32 fovDeg = camRead->verticalFovRadians * (180.0f / gp::math::Constants<gp::Float32>::pi);
            gp::Float32 nearP = camRead->nearPlane;
            gp::Float32 farP = camRead->farPlane;
            bool changed = false;
            ImGui::PropertyRow("Vertical FOV");
            changed |= ImGui::SliderFloat("##camFov", &fovDeg, 20.0f, 120.0f, "%.1f deg");
            ImGui::PropertyRow("Near Plane");
            changed |= ImGui::DragFloat("##camNear", &nearP, 0.01f, 0.01f, 10.0f, "%.3f m");
            ImGui::PropertyRow("Far Plane");
            changed |= ImGui::DragFloat("##camFar", &farP, 1.0f, 10.0f, 10000.0f, "%.1f m");
            if (changed)
            {
                if (gp::engine::CameraComponent* const camWrite = world.getMutable<gp::engine::CameraComponent>(entity))
                {
                    camWrite->verticalFovRadians = fovDeg * (gp::math::Constants<gp::Float32>::pi / 180.0f);
                    camWrite->nearPlane = nearP;
                    camWrite->farPlane = farP;
                }
            }
            ImGui::EndPropertyGrid();
        }
    }

    ImGui::End();
}

void EditorUI::drawStatsPanel(const EditorUIFrame& frame) noexcept
{
    const gp::Float32 uiScale = m_layer.getUIScale();
    const ImGuiViewport* const viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 16.0f * uiScale, viewport->WorkPos.y + 16.0f * uiScale),
        ImGuiCond_FirstUseEver,
        ImVec2(1.0f, 0.0f)
    );
    ImGui::SetNextWindowSize(ImVec2(340.0f * uiScale, 0.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Statistics", &m_showStatsPanel))
    {
        ImGui::End();
        return;
    }

    const gp::time::FrameTimeStats& timeStats = *frame.timeStats;
    const gp::Float32 frameMs = timeStats.unscaledDeltaTime * 1000.0f;

    if (ImGui::SectionHeader("Frame"))
    {
        ImGui::TextColored(frameBudgetColor(frameMs), "%.1f FPS", static_cast<gp::Float64>(timeStats.smoothedFps));
        ImGui::SameLine();
        ImGui::TextDisabled("%.2f ms", static_cast<gp::Float64>(frameMs));
        ImGui::PlotLines(
            "##frametimes",
            m_frameTimeHistory,
            static_cast<int>(kFrameTimeHistorySize),
            static_cast<int>(m_frameTimeHistoryOffset),
            nullptr,
            0.0f,
            33.3f,
            ImVec2(-FLT_MIN, 56.0f * uiScale)
        );
    }

    if (ImGui::SectionHeader("Device") && ImGui::BeginPropertyGrid("##device"))
    {
        char value[64]{};
        (void)gp::log::formatTo(value, "{}", frame.rhiName);
        propertyText("RHI", value);
        (void)gp::log::formatTo(value, "{} x {}", frame.viewportWidth, frame.viewportHeight);
        propertyText("Viewport", value);
        (void)gp::log::formatTo(value, "{}", static_cast<unsigned long long>(timeStats.frameIndex));
        propertyText("Frame index", value);
        ImGui::EndPropertyGrid();
    }

    if (ImGui::SectionHeader("Presentation"))
    {
        drawPresentationControls(frame.mainWindow);
    }

    if (ImGui::SectionHeader("Ray Tracing Cuts") && ImGui::BeginPropertyGrid("##rtcuts"))
    {
        const gp::renderer::ClusterRayTracingStats& cuts = frame.rayTracingCutStats;
        char value[64]{};
        (void)gp::log::formatTo(value, "{}", cuts.readyMeshCount);
        propertyText("Ready meshes", value);
        (void)gp::log::formatTo(value, "{} ({} tris)", cuts.builtMeshesLastFrame, cuts.builtPrimitivesLastFrame);
        propertyText("Built last frame", value);
        (void)gp::log::formatTo(value, "{}", cuts.deferredMeshesLastFrame);
        propertyText("Deferred by budget", value);
        (void)gp::log::formatTo(value, "{}", cuts.residentPrimitives);
        propertyText("Resident triangles", value);
        (void)gp::log::formatTo(value, "{:.2f} MiB", static_cast<gp::Float64>(cuts.blasBytes) / (1024.0 * 1024.0));
        propertyText("BLAS memory", value);
        ImGui::EndPropertyGrid();
    }

    if (ImGui::SectionHeader("Skinning") && ImGui::BeginPropertyGrid("##skinning"))
    {
        const gp::renderer::SkinningStats& skinning = frame.skinningStats;
        char value[64]{};
        (void)gp::log::formatTo(value, "{} ({} bind pose)", skinning.posedInstances, skinning.refPoseInstances);
        propertyText("Posed instances", value);
        (void)gp::log::formatTo(value, "{} ({} bones)", skinning.skinnedVertices, skinning.bones);
        propertyText("Skinned vertices", value);
        (void)gp::log::formatTo(value, "{} built, {} refitted", skinning.blasBuilds, skinning.blasRefits);
        propertyText("BLAS", value);
        (void)gp::log::formatTo(
            value, "{:.2f} MiB", static_cast<gp::Float64>(skinning.skinnedBytes) / (1024.0 * 1024.0)
        );
        propertyText("Copy memory", value);
        ImGui::EndPropertyGrid();
    }

    if (frame.streamingStats != nullptr && ImGui::SectionHeader("Asset Streaming") &&
        ImGui::BeginTable("##streamingstats", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
    {
        const gp::engine::RenderAssetStreamingStats& stats = *frame.streamingStats;
        const auto addCountRow = [](const char* const label, const gp::UInt32 count) -> void
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label);
            ImGui::TableNextColumn();
            ImGui::Text("%u", count);
        };
        const auto addBytesRow = [](const char* const label, const gp::UInt64 bytes) -> void
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label);
            ImGui::TableNextColumn();
            if (bytes >= 1024ull * 1024ull)
            {
                ImGui::Text("%.2f MiB", static_cast<gp::Float64>(bytes) / (1024.0 * 1024.0));
            }
            else if (bytes >= 1024ull)
            {
                ImGui::Text("%.1f KiB", static_cast<gp::Float64>(bytes) / 1024.0);
            }
            else
            {
                ImGui::Text("%llu B", static_cast<unsigned long long>(bytes));
            }
        };

        addCountRow("Unloaded", stats.unloadedCount);
        addCountRow("Loading", stats.loadingCount);
        addCountRow("Loaded", stats.loadedCount);
        addCountRow("Failed", stats.failedCount);
        addBytesRow("Upload / frame", stats.lastFrameUploadBytes);
        addBytesRow("Upload peak", stats.peakFrameUploadBytes);
        addBytesRow("Upload budget", stats.uploadBudgetBytes);
        addCountRow("Pending uploads", stats.pendingUploadCount);
        addCountRow("In-flight uploads", stats.inFlightUploadCount);
        addBytesRow("Resident memory", stats.residentBytes);
        if (stats.pageFetchedCount > 0u)
        {
            addCountRow("Page I/O reads", static_cast<gp::UInt32>(stats.pageIoReadCount));
            addCountRow("Pages fetched", static_cast<gp::UInt32>(stats.pageFetchedCount));
            addBytesRow("Page I/O bytes", stats.pageIoBytesRead);
            addBytesRow("Page decoded bytes", stats.pageDecodedBytes);
            addBytesRow("Page avg I/O", stats.pageIoBytesRead / stats.pageFetchedCount);
        }
        ImGui::EndTable();
    }

    if (ImGui::SectionHeader("Dear ImGui Renderer", false) &&
        ImGui::BeginTable("##uistats", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
    {
        const gp::imgui::ImGuiRendererStats& uiStats = m_layer.getRenderer().getStats();
        const auto addRow = [](const char* const label, const gp::UInt32 value) -> void
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label);
            ImGui::TableNextColumn();
            ImGui::Text("%u", value);
        };
        addRow("Draw calls", uiStats.drawCalls);
        addRow("Vertices", uiStats.vertexCount);
        addRow("Indices", uiStats.indexCount);
        addRow("Vertex capacity", uiStats.vertexCapacity);
        addRow("Index capacity", uiStats.indexCapacity);
        addRow("Resident textures", uiStats.residentTextures);
        addRow("Texture requests", uiStats.textureRequests);

        const ImGuiIO& io = ImGui::GetIO();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Capture");
        ImGui::TableNextColumn();
        ImGui::Text("mouse=%s kb=%s", io.WantCaptureMouse ? "yes" : "no", io.WantCaptureKeyboard ? "yes" : "no");
        ImGui::EndTable();
    }

    ImGui::End();
}

void EditorUI::drawPresentationControls(gp::hal::IWindow* const mainWindow) noexcept
{
    // Diagnostic aid for latency and frame-cap investigations. With VSync on, the swapchain uses MAILBOX/FIFO and the
    // observed rate is bounded by the display refresh and DWM composition; with VSync off it uses IMMEDIATE and only
    // the CPU pacer (`app.TargetFps`) limits the loop.
    if (!ImGui::BeginPropertyGrid("##present"))
    {
        return;
    }

    if (mainWindow != nullptr)
    {
        ImGui::PropertyRow("VSync");
        bool isVSyncEnabled = mainWindow->isVSyncEnabled();
        if (ImGui::ToggleSwitch("##vsync", &isVSyncEnabled))
        {
            mainWindow->setVSyncEnabled(isVSyncEnabled);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", mainWindow->isMaximized() ? "maximized" : "windowed");
    }

    gp::console::IConsoleVariable* const targetFpsVar =
        gp::console::IConsoleManager::get().findConsoleVariable("app.TargetFps");
    if (targetFpsVar != nullptr)
    {
        ImGui::PropertyRow("Target FPS");
        gp::Float32 targetFps = static_cast<gp::Float32>(targetFpsVar->getFloat64());
        if (ImGui::SliderFloat("##targetfps", &targetFps, 0.0f, 480.0f, targetFps <= 0.0f ? "Unlimited" : "%.0f"))
        {
            // Rejected only when a higher-priority source (command line, console) already owns the value.
            if (targetFpsVar->set(targetFps) != gp::console::ConsoleResult::Success)
            {
                GP_LOG_WARNING(LogEditor, "app.TargetFps update rejected by priority rules.");
            }
        }
    }

    ImGui::EndPropertyGrid();
}

}   // namespace gp::editor
