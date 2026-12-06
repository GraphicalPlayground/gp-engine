// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorUI.hpp"
#include "assets/RenderAssetBridge.hpp"
#include "console/ConsoleEnums.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "console/ImGuiConsoleDesc.hpp"
#include "DeferredRenderer.hpp"
#include "EditorLog.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // BeginViewportSideBar(), DockBuilder*(), ImStristr().
#include "ImGuiLayerDesc.hpp"
#include "renderer/ImGuiRendererDesc.hpp"
#include "renderer/ImGuiRHIRenderer.hpp"
#include "scene/SandboxScene.hpp"
#include "style/ImGuiDesign.hpp"
#include "style/ImGuiTheme.hpp"
#include "widgets/ImGuiColorWidgets.hpp"
#include "widgets/ImGuiEditorWidgets.hpp"
#include "widgets/ImGuiPropertyGrid.hpp"
#include "widgets/ImGuiVectorWidgets.hpp"
#include "window/IWindow.hpp"
#include <cstdio>

namespace gp::editor
{

namespace
{

/// @brief Width of each docked side column in the default layout, authored at 100 % scale.
constexpr gp::Float32 kSideDockWidth = 340.0f;

/// @brief Height of the Render Graph strip under the viewport in the default layout, authored at 100 % scale.
constexpr gp::Float32 kBottomDockHeight = 260.0f;

/// @brief Display names of `gp::renderer::BufferVisualization`, indexed by enumerator value.
constexpr const char* kBufferVisualizationNames[] = {
    "Off",  "Overview", "Lit",   "Base Color",  "World Normal", "Scene Depth", "Metallic / Roughness", "Light Tiles",
    "SSAO", "Velocity", "Bloom", "Shadow Mask", "Cluster ID",   "Triangle ID", "HW vs SW Raster"
};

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

    // Unreal-style drop-down console bound to the process-wide console manager (` / ² toggles it).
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
        drawOutlinerPanel();
    }
    if (m_showScenePanel)
    {
        drawScenePanel(*frame.scene, frame.rendererSettings);
    }
    if (m_showStatsPanel)
    {
        drawStatsPanel(frame);
    }
    if (m_showDetailsPanel)
    {
        drawDetailsPanel();
    }
    m_isRenderGraphPanelVisible =
        m_showRenderGraphPanel && frame.renderGraph != nullptr &&
        m_renderGraphPanel.draw(
            *frame.renderGraph, m_showRenderGraphPanel, m_layer.getUIScale(), &frame.scene->debugInspectTexture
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

    // Engine badge in the accent color, like the product logo slot in UE5 / Anvil title bars.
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
    (void)std::snprintf(
        readout,
        sizeof(readout),
        "%.0f FPS  %.2f ms",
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
            (void)std::snprintf(
                rhiName, sizeof(rhiName), "%.*s", static_cast<int>(frame.rhiName.size()), frame.rhiName.data()
            );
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

    // Edge to edge: the image is the panel's content, as in UE5 / REDengine level viewports.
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
        (void)ImGui::InvisibleButton(
            "##ViewportCanvas",
            size,
            ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle
        );
        if (ImGui::IsItemHovered() &&
            (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
        {
            ImGui::SetWindowFocus();
        }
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
            (void)std::snprintf(
                readout,
                sizeof(readout),
                "%u x %u  |  Inspect: %s",
                m_viewportPixelWidth,
                m_viewportPixelHeight,
                frame.scene->debugInspectTexture.baseCString()
            );
        }
        else
        {
            (void)std::snprintf(
                readout,
                sizeof(readout),
                "%u x %u  |  %s%s%s",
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

void EditorUI::drawOutlinerPanel() noexcept
{
    /// @brief One row of the sandbox hierarchy (the objects the editor renders).
    struct OutlinerItem
    {
        const char* label;
        const char* type;
    };

    static constexpr OutlinerItem kItems[] = {
        {         "Sandbox",       "World" },
        { "Viewport Camera",      "Camera" },
        {            "Cube", "Static Mesh" },
        {           "Floor", "Static Mesh" },
        {     "Point Light", "Point Light" },
    };
    static constexpr gp::Int32 kItemCount = static_cast<gp::Int32>(sizeof(kItems) / sizeof(kItems[0]));

    if (!ImGui::Begin("Outliner", &m_showOutlinerPanel))
    {
        ImGui::End();
        return;
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    (void)ImGui::SearchBox("##outlinerSearch", m_outlinerQuery, sizeof(m_outlinerQuery), "Search...");
    const bool isFiltering = m_outlinerQuery[0] != '\0';

    const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                                       ImGuiTableFlags_NoSavedSettings;
    // Leave one line for the "N items (1 selected)" footer every AAA outliner keeps under its list.
    const ImVec2 tableSize(0.0f, -ImGui::GetTextLineHeightWithSpacing());
    if (ImGui::BeginTable("##outliner", 2, tableFlags, tableSize))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Item Label", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 100.0f * m_layer.getUIScale());
        ImGui::TableHeadersRow();

        const ImGuiTreeNodeFlags rowFlags =
            ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        const auto selectedFlag = [this](const gp::Int32 index) -> ImGuiTreeNodeFlags
        {
            return m_outlinerSelection == index ? ImGuiTreeNodeFlags_Selected : ImGuiTreeNodeFlags_None;
        };

        // While searching, matches are listed flat (the hierarchy would only add empty parents), as UE5 does.
        bool isRootOpen = true;
        if (!isFiltering)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            isRootOpen =
                ImGui::TreeNodeEx(kItems[0].label, rowFlags | ImGuiTreeNodeFlags_DefaultOpen | selectedFlag(0));
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            {
                m_outlinerSelection = 0;
            }
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", kItems[0].type);
        }

        if (isRootOpen)
        {
            for (gp::Int32 index = 1; index < kItemCount; ++index)
            {
                if (isFiltering && ImStristr(kItems[index].label, nullptr, m_outlinerQuery, nullptr) == nullptr)
                {
                    continue;
                }
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TreeNodeEx(
                    kItems[index].label,
                    rowFlags | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | selectedFlag(index)
                );
                if (ImGui::IsItemClicked())
                {
                    m_outlinerSelection = index;
                }
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", kItems[index].type);
            }
            if (!isFiltering)
            {
                ImGui::TreePop();
            }
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("%d items (1 selected)", kItemCount);

    ImGui::End();
}

void EditorUI::drawScenePanel(
    SandboxScene& scene, gp::renderer::DeferredRendererSettings* const rendererSettings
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
        if (ImGui::SectionHeader("Shadows & AO") && ImGui::BeginPropertyGrid("##shadowsao"))
        {
            ImGui::PropertyRow("Shadows (CSM)");
            ImGui::ToggleSwitch("##shadows", &rendererSettings->enableShadows);
            ImGui::PropertyRow("Shadow Dist.");
            ImGui::SliderFloat("##shadowdist", &rendererSettings->shadowMaxDistance, 5.0f, 100.0f, "%.1f m");

            ImGui::PropertyRow("SSAO");
            ImGui::ToggleSwitch("##ssao", &rendererSettings->enableSSAO);
            ImGui::PropertyRow("AO Radius");
            ImGui::SliderFloat("##ssaoradius", &rendererSettings->ssaoRadius, 0.1f, 2.0f, "%.2f m");
            ImGui::PropertyRow("AO Intensity");
            ImGui::SliderFloat("##ssaointensity", &rendererSettings->ssaoIntensity, 0.0f, 3.0f, "%.2f");
            ImGui::EndPropertyGrid();
        }

        if (ImGui::SectionHeader("Bloom & Exposure") && ImGui::BeginPropertyGrid("##postfx"))
        {
            ImGui::PropertyRow("Bloom");
            ImGui::ToggleSwitch("##bloom", &rendererSettings->enableBloom);
            ImGui::PropertyRow("Threshold");
            ImGui::SliderFloat("##bloomthreshold", &rendererSettings->bloomThreshold, 0.1f, 4.0f, "%.2f");
            ImGui::PropertyRow("Intensity");
            ImGui::SliderFloat("##bloomintensity", &rendererSettings->bloomIntensity, 0.0f, 1.0f, "%.2f");

            ImGui::PropertyRow("Auto-Exposure");
            ImGui::ToggleSwitch("##autoexposure", &rendererSettings->enableAutoExposure);
            ImGui::PropertyRow("Adapt Speed");
            ImGui::SliderFloat("##adaptspeed", &rendererSettings->autoExposureSpeed, 0.2f, 10.0f, "%.1f");
            ImGui::PropertyRow("Exposure Bias");
            ImGui::SliderFloat("##exposure", &rendererSettings->exposure, 0.1f, 4.0f, "%.2f");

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

void EditorUI::drawDetailsPanel() noexcept
{
    // Defaults the reset arrows compare against (UE5 shows the arrow only while a property differs from its CDO).
    static constexpr gp::math::Vector3<gp::Float32> kDefaultLocation{ 0.0f, 0.0f, 0.0f };
    static constexpr gp::math::Vector3<gp::Float32> kDefaultRotation{ 0.0f, 0.0f, 0.0f };
    static constexpr gp::math::Vector3<gp::Float32> kDefaultScale{ 1.0f, 1.0f, 1.0f };
    static constexpr gp::math::Vector2<gp::Float32> kDefaultTiling{ 1.0f, 1.0f };
    static constexpr gp::math::Vector4<gp::Float32> kDefaultPlane{ 0.0f, 1.0f, 0.0f, 0.0f };
    static constexpr gp::math::Color kDefaultTint{ 255u, 255u, 255u, 255u };
    static constexpr gp::math::LinearColor kDefaultEmissive{ 0.0f, 0.0f, 0.0f, 1.0f };

    const gp::Float32 uiScale = m_layer.getUIScale();
    ImGui::SetNextWindowSize(ImVec2(380.0f * uiScale, 0.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Details", &m_showDetailsPanel))
    {
        ImGui::End();
        return;
    }

    if (ImGui::SectionHeader("Transform") && ImGui::BeginPropertyGrid("##transform"))
    {
        ImGui::PropertyRow("Location");
        ImGui::DragVector("##location", m_detailsLocation, 1.0f, 0.0, 0.0, "%.1f", 0, &kDefaultLocation);
        ImGui::PropertyRow("Rotation");
        ImGui::DragVector("##rotation", m_detailsRotation, 0.5f, 0.0, 0.0, "%.1f\xC2\xB0", 0, &kDefaultRotation);
        ImGui::PropertyRow("Scale");
        ImGui::DragVector("##scale", m_detailsScale, 0.01f, 0.0, 0.0, "%.2f", 0, &kDefaultScale);
        ImGui::EndPropertyGrid();
    }

    if (ImGui::SectionHeader("Material") && ImGui::BeginPropertyGrid("##material"))
    {
        ImGui::PropertyRow("Tint");
        ImGui::ColorEdit("##tint", m_detailsTint, 0, &kDefaultTint);
        ImGui::PropertyRow("Emissive");
        ImGui::ColorEdit("##emissive", m_detailsEmissive, 0, &kDefaultEmissive);
        ImGui::PropertyRow("UV Tiling");
        ImGui::DragVector("##tiling", m_detailsTiling, 0.01f, 0.01, 64.0, "%.2f", 0, &kDefaultTiling);
        ImGui::PropertyRow("Clip Plane");
        ImGui::DragVector("##plane", m_detailsPlane, 0.01f, 0.0, 0.0, "%.3f", 0, &kDefaultPlane);
        ImGui::EndPropertyGrid();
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
        (void)std::snprintf(value, sizeof(value), "%.*s", static_cast<int>(frame.rhiName.size()), frame.rhiName.data());
        propertyText("RHI", value);
        (void)std::snprintf(value, sizeof(value), "%u x %u", frame.viewportWidth, frame.viewportHeight);
        propertyText("Viewport", value);
        (void)std::snprintf(value, sizeof(value), "%llu", static_cast<unsigned long long>(timeStats.frameIndex));
        propertyText("Frame index", value);
        ImGui::EndPropertyGrid();
    }

    if (ImGui::SectionHeader("Presentation"))
    {
        drawPresentationControls(frame.mainWindow);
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
