// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "style/ImGuiTheme.hpp"
#include "imgui.h"

namespace gp::imgui
{

namespace
{

/// @brief Converts a `0xRRGGBB` sRGB literal to an `ImVec4` (the form design tools and style guides speak in).
/// @param[in] rgb Packed 8-bit-per-channel color.
/// @param[in] alpha Opacity in `[0, 1]`.
/// @return Normalized color.
[[nodiscard]] constexpr ImVec4 fromHex(const gp::UInt32 rgb, const gp::Float32 alpha = 1.0f) noexcept
{
    return ImVec4(
        static_cast<gp::Float32>((rgb >> 16u) & 0xFFu) / 255.0f,
        static_cast<gp::Float32>((rgb >> 8u) & 0xFFu) / 255.0f,
        static_cast<gp::Float32>(rgb & 0xFFu) / 255.0f,
        alpha
    );
}

/// @brief Returns @p color with its alpha replaced.
/// @param[in] color Source color.
/// @param[in] alpha New opacity.
/// @return Re-alpha'd color.
[[nodiscard]] constexpr ImVec4 withAlpha(const ImVec4& color, const gp::Float32 alpha) noexcept
{
    return ImVec4(color.x, color.y, color.z, alpha);
}

/// @brief Blends @p color toward white (hover/pressed variants of the accent).
/// @param[in] color Source color.
/// @param[in] amount Blend factor in `[0, 1]`.
/// @return Lightened opaque color.
[[nodiscard]] constexpr ImVec4 lighten(const ImVec4& color, const gp::Float32 amount) noexcept
{
    return ImVec4(
        color.x + (1.0f - color.x) * amount,
        color.y + (1.0f - color.y) * amount,
        color.z + (1.0f - color.z) * amount,
        1.0f
    );
}

/// @brief Default `Modern` accent: the selection blue of Unreal Engine 5's Slate editor.
constexpr ImVec4 kModernAccent = fromHex(0x0E7AF0);

/// @brief Base font size of the `Modern` theme at 100 % DPI (Mona Sans, see `addThemeFont()` in ImGuiDesign.hpp).
constexpr gp::Float32 kModernFontSize = 14.0f;

/// @brief Writes the `Modern` metrics (unscaled, authored at 100 % DPI).
/// @details Deconstructive note: AAA editors (UE5, REDengine, Anvil) read "professional" mostly through *density* and
///          *discipline*, not decoration. Every control is 22 px tall (14 px text + 2 x 4 px padding), spacing sits on
///          a strict 2/4 px grid, panels are square, and only controls get a small 3 px rounding. Panels are not
///          outlined by light borders: they are cut out of a near-black dock background by 3 px gaps, the "machined"
///          look of Slate and Qt-based tools.
/// @param[in,out] style Style receiving the metrics.
void applyModernMetrics(ImGuiStyle& style) noexcept
{
    style.FontSizeBase = kModernFontSize;

    style.WindowPadding = ImVec2(8.0f, 8.0f);
    style.FramePadding = ImVec2(6.0f, 4.0f);
    style.CellPadding = ImVec2(6.0f, 3.0f);
    style.ItemSpacing = ImVec2(6.0f, 4.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 4.0f);
    style.TouchExtraPadding = ImVec2(0.0f, 0.0f);
    style.IndentSpacing = 14.0f;
    style.ScrollbarSize = 10.0f;
    style.GrabMinSize = 8.0f;

    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = 1.0f;
    style.TabBarOverlineSize = 2.0f;
    style.DockingSeparatorSize = 3.0f;
    style.SeparatorTextBorderSize = 1.0f;

    style.WindowRounding = 0.0f;
    style.ChildRounding = 0.0f;
    style.FrameRounding = 3.0f;
    style.PopupRounding = 3.0f;
    style.ScrollbarRounding = 2.0f;
    style.GrabRounding = 2.0f;
    style.TabRounding = 3.0f;

    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_None;   // Clean title bars and dock tabs (UE5 style).
    style.ColorButtonPosition = ImGuiDir_Left;
    style.SeparatorTextAlign = ImVec2(0.0f, 0.5f);
    style.SeparatorTextPadding = ImVec2(0.0f, 3.0f);
    style.TreeLinesFlags = ImGuiTreeNodeFlags_DrawLinesToNodes;   // Outliner-style hierarchy guides.
    style.DisabledAlpha = 0.40f;
}

/// @brief Writes the `Modern` neutral palette (everything except the accent slots).
/// @details Strictly neutral greys (no tint), layered from darkest (deepest) to lightest (closest to the user):
///          dock gaps < title bars and inactive tabs < panels < category headers < buttons, while input fields are
///          *recessed* almost to black. Hairline borders are darker than the surfaces they separate (a carved edge),
///          never lighter (a drawn outline): the single biggest difference between a tool and a toy.
/// @param[in,out] colors Color table to fill (`ImGuiStyle::Colors`).
void applyModernPalette(ImVec4* const colors) noexcept
{
    const ImVec4 text = fromHex(0xD2D2D2);
    const ImVec4 textDim = fromHex(0x7E7E7E);
    const ImVec4 surfaceDeep = fromHex(0x0E0E0E);     // Dock gaps, empty dock space.
    const ImVec4 surfaceTitle = fromHex(0x161616);    // Title bars, menu bar, inactive tabs.
    const ImVec4 surfacePanel = fromHex(0x232323);    // Window bodies, selected tabs.
    const ImVec4 surfaceHeader = fromHex(0x2E2E2E);   // Category headers, table headers.
    const ImVec4 surfaceRecess = fromHex(0x0F0F0F);   // Input fields.
    const ImVec4 surfaceRaised = fromHex(0x363636);   // Buttons.
    const ImVec4 surfaceHover = fromHex(0x484848);
    const ImVec4 border = fromHex(0x090909);

    colors[ImGuiCol_Text] = text;
    colors[ImGuiCol_TextDisabled] = textDim;
    colors[ImGuiCol_WindowBg] = surfacePanel;
    colors[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_PopupBg] = withAlpha(fromHex(0x1B1B1B), 0.99f);
    colors[ImGuiCol_Border] = border;
    colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

    colors[ImGuiCol_FrameBg] = surfaceRecess;
    colors[ImGuiCol_FrameBgHovered] = fromHex(0x161616);
    colors[ImGuiCol_FrameBgActive] = fromHex(0x0A0A0A);

    colors[ImGuiCol_TitleBg] = surfaceTitle;
    colors[ImGuiCol_TitleBgActive] = surfaceTitle;
    colors[ImGuiCol_TitleBgCollapsed] = surfaceTitle;
    colors[ImGuiCol_MenuBarBg] = surfaceTitle;

    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_ScrollbarGrab] = fromHex(0x3C3C3C);
    colors[ImGuiCol_ScrollbarGrabHovered] = fromHex(0x525252);

    colors[ImGuiCol_Button] = surfaceRaised;
    colors[ImGuiCol_ButtonHovered] = surfaceHover;

    colors[ImGuiCol_HeaderHovered] = fromHex(0x3A3A3A);

    colors[ImGuiCol_Separator] = border;
    colors[ImGuiCol_ResizeGrip] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

    colors[ImGuiCol_Tab] = surfaceTitle;
    colors[ImGuiCol_TabHovered] = fromHex(0x2C2C2C);
    colors[ImGuiCol_TabSelected] = surfacePanel;
    colors[ImGuiCol_TabDimmed] = surfaceTitle;
    colors[ImGuiCol_TabDimmedSelected] = surfacePanel;
    colors[ImGuiCol_DockingEmptyBg] = surfaceDeep;

    colors[ImGuiCol_PlotHistogramHovered] = fromHex(0xF2A93B);
    colors[ImGuiCol_PlotLinesHovered] = fromHex(0xF2A93B);

    colors[ImGuiCol_TableHeaderBg] = surfaceHeader;
    colors[ImGuiCol_TableBorderStrong] = border;
    colors[ImGuiCol_TableBorderLight] = fromHex(0x1A1A1A);
    colors[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.022f);

    colors[ImGuiCol_TreeLines] = fromHex(0x444444);
    colors[ImGuiCol_UnsavedMarker] = fromHex(0xF2A93B);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.0f, 1.0f, 1.0f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.55f);
    colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.60f);
}

}   // namespace

void applyTheme(const ImGuiTheme theme, ImGuiStyle& style) noexcept
{
    switch (theme)
    {
    case ImGuiTheme::Light:
        ImGui::StyleColorsLight(&style);
        break;
    case ImGuiTheme::Classic:
        ImGui::StyleColorsClassic(&style);
        break;
    case ImGuiTheme::Modern:
        style = ImGuiStyle();
        ImGui::StyleColorsDark(&style);   // Baseline for any slot added by future ImGui versions.
        applyModernMetrics(style);
        applyModernPalette(style.Colors);
        applyAccentColor(kModernAccent, style);
        break;
    case ImGuiTheme::Dark:
    default:
        ImGui::StyleColorsDark(&style);
        break;
    }
}

void applyAccentColor(const ImVec4& accent, ImGuiStyle& style) noexcept
{
    const ImVec4 base = withAlpha(accent, 1.0f);
    const ImVec4 bright = lighten(base, 0.20f);
    ImVec4* const colors = style.Colors;

    colors[ImGuiCol_CheckMark] = base;
    colors[ImGuiCol_SliderGrab] = base;
    colors[ImGuiCol_SliderGrabActive] = bright;
    colors[ImGuiCol_ButtonActive] = base;
    colors[ImGuiCol_Header] = withAlpha(base, 0.50f);   // Selected outliner rows and selectables.
    colors[ImGuiCol_HeaderActive] = withAlpha(base, 0.70f);
    colors[ImGuiCol_ScrollbarGrabActive] = base;
    colors[ImGuiCol_SeparatorHovered] = withAlpha(base, 0.60f);
    colors[ImGuiCol_SeparatorActive] = base;
    colors[ImGuiCol_ResizeGripHovered] = withAlpha(base, 0.60f);
    colors[ImGuiCol_ResizeGripActive] = base;
    colors[ImGuiCol_InputTextCursor] = bright;
    colors[ImGuiCol_TabSelectedOverline] = base;
    colors[ImGuiCol_TabDimmedSelectedOverline] = withAlpha(base, 0.35f);
    colors[ImGuiCol_DockingPreview] = withAlpha(base, 0.55f);
    colors[ImGuiCol_PlotLines] = bright;
    colors[ImGuiCol_PlotHistogram] = base;
    colors[ImGuiCol_TextLink] = bright;
    colors[ImGuiCol_TextSelectedBg] = withAlpha(base, 0.35f);
    colors[ImGuiCol_DragDropTarget] = bright;
    colors[ImGuiCol_DragDropTargetBg] = withAlpha(base, 0.12f);
    colors[ImGuiCol_NavCursor] = bright;
}

}   // namespace gp::imgui
