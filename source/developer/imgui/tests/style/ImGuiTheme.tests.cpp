// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "style/ImGuiTheme.hpp"
#include "imgui.h"
#include "style/ImGuiDesign.hpp"
#include <gtest/gtest.h>

namespace gp::imgui::tests
{

namespace
{

/// @brief Rec. 709 relative luminance (sRGB values treated as linear; sufficient for an ordering check).
[[nodiscard]] gp::Float32 luminance(const ImVec4& color) noexcept
{
    return 0.2126f * color.x + 0.7152f * color.y + 0.0722f * color.z;
}

/// @brief Asserts two colors match component-wise.
void expectColorEq(const ImVec4& actual, const ImVec4& expected)
{
    EXPECT_FLOAT_EQ(actual.x, expected.x);
    EXPECT_FLOAT_EQ(actual.y, expected.y);
    EXPECT_FLOAT_EQ(actual.z, expected.z);
    EXPECT_FLOAT_EQ(actual.w, expected.w);
}

}   // namespace

TEST(ImGuiThemeTest, StockThemesOnlyRewriteColors)
{
    ImGuiStyle style;
    style.WindowRounding = 7.0f;
    style.FramePadding = ImVec2(3.0f, 2.0f);

    applyTheme(ImGuiTheme::Dark, style);

    ImGuiStyle reference;
    ImGui::StyleColorsDark(&reference);
    EXPECT_FLOAT_EQ(style.WindowRounding, 7.0f);
    EXPECT_FLOAT_EQ(style.FramePadding.x, 3.0f);
    expectColorEq(style.Colors[ImGuiCol_WindowBg], reference.Colors[ImGuiCol_WindowBg]);
}

TEST(ImGuiThemeTest, ModernRewritesMetrics)
{
    ImGuiStyle style;
    style.WindowRounding = 0.0f;
    style.FontSizeBase = 0.0f;

    applyTheme(ImGuiTheme::Modern, style);

    EXPECT_GT(style.FrameRounding, 0.0f);
    EXPECT_GT(style.TabBarOverlineSize, 0.0f);
    EXPECT_GT(style.FrameBorderSize, 0.0f);
    EXPECT_EQ(style.WindowMenuButtonPosition, ImGuiDir_None);
    // Dense like AAA editors (14 px Roboto), but never below the size where UI text stays legible.
    EXPECT_GE(style.FontSizeBase, 13.0f);
    EXPECT_FLOAT_EQ(style.WindowRounding, 0.0f);   // Square, docked panels.
}

TEST(ImGuiThemeTest, ModernLayersSurfacesAndKeepsTextReadable)
{
    ImGuiStyle style;
    applyTheme(ImGuiTheme::Modern, style);
    const ImVec4* const colors = style.Colors;

    EXPECT_LT(luminance(colors[ImGuiCol_FrameBg]), luminance(colors[ImGuiCol_WindowBg]));   // Recessed inputs.
    EXPECT_LT(luminance(colors[ImGuiCol_TitleBg]), luminance(colors[ImGuiCol_WindowBg]));
    EXPECT_LT(luminance(colors[ImGuiCol_WindowBg]), luminance(colors[ImGuiCol_Button]));    // Raised buttons.
    EXPECT_LT(luminance(colors[ImGuiCol_Button]), luminance(colors[ImGuiCol_ButtonHovered]));
    EXPECT_GT(luminance(colors[ImGuiCol_Text]) - luminance(colors[ImGuiCol_WindowBg]), 0.6f);
    EXPECT_GT(luminance(colors[ImGuiCol_TextDisabled]), luminance(colors[ImGuiCol_WindowBg]));
}

TEST(ImGuiThemeTest, ModernSeedsAccentSlots)
{
    ImGuiStyle style;
    applyTheme(ImGuiTheme::Modern, style);

    const ImVec4 accent = style.Colors[ImGuiCol_CheckMark];
    expectColorEq(style.Colors[ImGuiCol_SliderGrab], accent);
    expectColorEq(style.Colors[ImGuiCol_TabSelectedOverline], accent);
    expectColorEq(style.Colors[ImGuiCol_ButtonActive], accent);
    // The accent is saturated (blue-dominant), unlike the neutral greys around it.
    EXPECT_GT(accent.z, accent.x + 0.3f);
}

TEST(ImGuiThemeTest, AccentColorRetintsAccentSlotsOnly)
{
    ImGuiStyle style;
    applyTheme(ImGuiTheme::Modern, style);
    const ImVec4 windowBg = style.Colors[ImGuiCol_WindowBg];
    const ImVec4 text = style.Colors[ImGuiCol_Text];
    const ImVec4 button = style.Colors[ImGuiCol_Button];

    const ImVec4 orange(0.95f, 0.55f, 0.10f, 0.25f);   // Input alpha is ignored.
    applyAccentColor(orange, style);

    expectColorEq(style.Colors[ImGuiCol_CheckMark], ImVec4(0.95f, 0.55f, 0.10f, 1.0f));
    expectColorEq(style.Colors[ImGuiCol_TabSelectedOverline], ImVec4(0.95f, 0.55f, 0.10f, 1.0f));
    EXPECT_FLOAT_EQ(style.Colors[ImGuiCol_TextSelectedBg].x, 0.95f);
    EXPECT_LT(style.Colors[ImGuiCol_TextSelectedBg].w, 1.0f);      // Selection must not hide the text.
    EXPECT_GT(style.Colors[ImGuiCol_SliderGrabActive].y, 0.55f);   // Pressed variant is lighter.

    expectColorEq(style.Colors[ImGuiCol_WindowBg], windowBg);
    expectColorEq(style.Colors[ImGuiCol_Text], text);
    expectColorEq(style.Colors[ImGuiCol_Button], button);
}

TEST(ImGuiThemeTest, ModernBordersAreCarvedNotDrawn)
{
    ImGuiStyle style;
    applyTheme(ImGuiTheme::Modern, style);

    // Hairlines darker than every surface they separate read as machined edges, not outlines.
    EXPECT_LT(luminance(style.Colors[ImGuiCol_Border]), luminance(style.Colors[ImGuiCol_WindowBg]));
    EXPECT_LT(luminance(style.Colors[ImGuiCol_Border]), luminance(style.Colors[ImGuiCol_TitleBg]));
}

TEST(ImGuiThemeTest, AddThemeFontLoadsEmbeddedAndDefaultFonts)
{
    ImGuiContext* const context = ImGui::CreateContext();
    ImFontAtlas& atlas = *ImGui::GetIO().Fonts;

    const ImFont* const modernFont = addThemeFont(ImGuiTheme::Modern, atlas);
    const ImFont* const darkFont = addThemeFont(ImGuiTheme::Dark, atlas);

    EXPECT_NE(modernFont, nullptr);
    EXPECT_NE(darkFont, nullptr);
    EXPECT_NE(modernFont, darkFont);
    clearThemeFonts();   // The registry points into this context's atlas.
    ImGui::DestroyContext(context);
}

}   // namespace gp::imgui::tests
