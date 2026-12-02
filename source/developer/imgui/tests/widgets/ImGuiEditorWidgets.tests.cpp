// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiEditorWidgets.hpp"
#include "imgui.h"
#include "ImGuiWidgetTestHarness.hpp"
#include "style/ImGuiDesign.hpp"
#include <gtest/gtest.h>

namespace gp::imgui::tests
{

namespace
{

using ImGuiEditorWidgetsTest = ImGuiWidgetTest;

}   // namespace

TEST_F(ImGuiEditorWidgetsTest, SearchBoxClearButtonEmptiesQuery)
{
    char query[32] = "cube";
    const auto draw = [&query]() -> bool
    {
        return ImGui::SearchBox("##search", query, sizeof(query));
    };

    EXPECT_FALSE(runFrame(draw));
    const ImVec2 clearSlot(m_widgetMax.x - 4.0f, rowCenterY());

    EXPECT_TRUE(click(clearSlot, draw));
    EXPECT_EQ(query[0], '\0');
}

TEST_F(ImGuiEditorWidgetsTest, SearchBoxHasNoClearButtonWhileEmpty)
{
    char query[32] = "";
    const auto draw = [&query]() -> bool
    {
        return ImGui::SearchBox("##search", query, sizeof(query));
    };

    EXPECT_FALSE(runFrame(draw));
    // The same spot only focuses the text field: nothing to clear, nothing changed.
    EXPECT_FALSE(click(ImVec2(m_widgetMax.x - 4.0f, rowCenterY()), draw));
    EXPECT_EQ(query[0], '\0');
}

TEST_F(ImGuiEditorWidgetsTest, IconToolbarButtonIsSquareAndClickable)
{
    const auto draw = []() -> bool
    {
        return ImGui::ToolbarButton("##play", ToolbarIcon::Play, true, "Play");
    };

    EXPECT_FALSE(runFrame(draw));
    EXPECT_FLOAT_EQ(m_widgetMax.x - m_widgetMin.x, ImGui::GetFrameHeight());
    EXPECT_FLOAT_EQ(m_widgetMax.y - m_widgetMin.y, ImGui::GetFrameHeight());

    const ImVec2 center((m_widgetMin.x + m_widgetMax.x) * 0.5f, rowCenterY());
    EXPECT_TRUE(click(center, draw));
}

TEST_F(ImGuiEditorWidgetsTest, TextToolbarButtonFitsItsLabel)
{
    const auto draw = []() -> bool
    {
        return ImGui::ToolbarButton("Wireframe");
    };

    EXPECT_FALSE(runFrame(draw));
    EXPECT_GT(m_widgetMax.x - m_widgetMin.x, ImGui::CalcTextSize("Wireframe").x);
}

TEST_F(ImGuiEditorWidgetsTest, SectionHeaderTogglesOnClick)
{
    const auto draw = []() -> bool
    {
        return ImGui::SectionHeader("Transform");
    };

    EXPECT_TRUE(runFrame(draw));   // Open by default.
    const ImVec2 header(m_widgetMin.x + 40.0f, (m_widgetMin.y + m_widgetMax.y) * 0.5f);
    (void)click(header, draw);
    EXPECT_FALSE(runFrame(draw));
}

TEST_F(ImGuiEditorWidgetsTest, ActionButtonClickReturnsTrueAndFitsLabel)
{
    const auto draw = []() -> bool
    {
        return ImGui::ActionButton("Reset Camera", ButtonVariant::Primary);
    };

    EXPECT_FALSE(runFrame(draw));
    EXPECT_GT(m_widgetMax.x - m_widgetMin.x, ImGui::CalcTextSize("Reset Camera").x);
    EXPECT_FLOAT_EQ(m_widgetMax.y - m_widgetMin.y, ImGui::GetFrameHeight());
    EXPECT_TRUE(click(ImVec2((m_widgetMin.x + m_widgetMax.x) * 0.5f, rowCenterY()), draw));
}

TEST_F(ImGuiEditorWidgetsTest, ActionButtonNegativeWidthFillsRemainingSpace)
{
    const auto draw = []() -> bool
    {
        return ImGui::ActionButton("Fill", ButtonVariant::Default, -1.0f);
    };

    EXPECT_FALSE(runFrame(draw));
    EXPECT_GT(m_widgetMax.x - m_widgetMin.x, 300.0f);
}

TEST_F(ImGuiEditorWidgetsTest, AnimatedCheckboxFlipsItsValueOnClick)
{
    bool value = false;
    const auto draw = [&value]() -> bool
    {
        return ImGui::AnimatedCheckbox("Wireframe", &value);
    };

    EXPECT_FALSE(runFrame(draw));
    EXPECT_TRUE(click(ImVec2(m_widgetMin.x + 6.0f, rowCenterY()), draw));
    EXPECT_TRUE(value);
    EXPECT_TRUE(click(ImVec2(m_widgetMin.x + 6.0f, rowCenterY()), draw));
    EXPECT_FALSE(value);
}

TEST_F(ImGuiEditorWidgetsTest, ToggleSwitchFlipsItsValueOnClick)
{
    bool value = true;
    const auto draw = [&value]() -> bool
    {
        return ImGui::ToggleSwitch("VSync", &value);
    };

    EXPECT_FALSE(runFrame(draw));
    EXPECT_TRUE(click(ImVec2(m_widgetMin.x + 6.0f, rowCenterY()), draw));
    EXPECT_FALSE(value);
}

TEST_F(ImGuiEditorWidgetsTest, AnimateTowardsSnapsFirstThenConvergesAndRespectsMotionSwitch)
{
    gp::Float32 value = -1.0f;
    gp::Float32 target = 0.0f;
    const auto draw = [&value, &target]() -> bool
    {
        value = animateTowards(ImGui::GetID("anim"), target, motion::kToggle);
        return false;
    };

    (void)runFrame(draw);
    EXPECT_FLOAT_EQ(value, 0.0f);   // First sight starts at the target.

    target = 1.0f;
    (void)runFrame(draw);
    EXPECT_GT(value, 0.0f);
    EXPECT_LT(value, 1.0f);   // Mid-flight after one 16 ms frame of a 150 ms animation.

    for (gp::Int32 frame = 0; frame < 60; ++frame)
    {
        (void)runFrame(draw);
    }
    EXPECT_FLOAT_EQ(value, 1.0f);   // Settled and snapped.

    setMotionEnabled(false);
    target = 0.0f;
    (void)runFrame(draw);
    EXPECT_FLOAT_EQ(value, 0.0f);   // Reduced motion: instant.
    setMotionEnabled(true);
}

TEST_F(ImGuiEditorWidgetsTest, ThemeFontFallsBackToCurrentFontWithoutRegistry)
{
    clearThemeFonts();
    const auto draw = []() -> bool
    {
        pushThemeFont(FontRole::Mono);
        const bool isSame = getThemeFont(FontRole::Mono) == ImGui::GetFont();
        popThemeFont();
        return isSame;
    };

    EXPECT_TRUE(runFrame(draw));
}

}   // namespace gp::imgui::tests
