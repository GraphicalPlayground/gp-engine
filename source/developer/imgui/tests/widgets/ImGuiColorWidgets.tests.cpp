// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiColorWidgets.hpp"
#include "imgui.h"
#include "ImGuiWidgetTestHarness.hpp"
#include "maths/color/Color.hpp"
#include "maths/color/LinearColor.hpp"
#include <gtest/gtest.h>

namespace gp::imgui::tests
{

namespace
{

using ImGuiColorWidgetsTest = ImGuiWidgetTest;

}   // namespace

TEST_F(ImGuiColorWidgetsTest, BothOverloadsAreIdleWithoutInput)
{
    gp::math::Color tint(10u, 20u, 30u, 40u);
    gp::math::LinearColor emissive(4.0f, 0.5f, 0.0f, 1.0f);

    const bool isChanged = runFrame(
        [&tint, &emissive]() -> bool
    {
        bool changed = ImGui::ColorEdit("##tint", tint);
        changed |= ImGui::ColorEdit("##emissive", emissive);
        return changed;
    }
    );

    EXPECT_FALSE(isChanged);
    EXPECT_EQ(tint, gp::math::Color(10u, 20u, 30u, 40u));
    EXPECT_EQ(emissive, gp::math::LinearColor(4.0f, 0.5f, 0.0f, 1.0f));
}

TEST_F(ImGuiColorWidgetsTest, ClickingSwatchOpensPicker)
{
    gp::math::Color tint(255u, 0u, 0u, 255u);
    const auto draw = [&tint]() -> bool
    {
        return ImGui::ColorEdit("##tint", tint);
    };

    (void)runFrame(draw);
    const bool isChanged = click(ImVec2(m_widgetMin.x + 20.0f, rowCenterY()), draw);

    EXPECT_FALSE(isChanged);   // Opening the picker is not an edit.
    EXPECT_TRUE(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
}

TEST_F(ImGuiColorWidgetsTest, ResetArrowRestoresColorDefault)
{
    gp::math::Color tint(12u, 34u, 56u, 78u);
    const gp::math::Color defaultTint(255u, 255u, 255u, 255u);
    const auto draw = [&tint, &defaultTint]() -> bool
    {
        return ImGui::ColorEdit("##tint", tint, 0, &defaultTint);
    };

    (void)runFrame(draw);

    EXPECT_TRUE(click(resetSlotCenter(), draw));
    EXPECT_EQ(tint, defaultTint);
    EXPECT_FALSE(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
}

TEST_F(ImGuiColorWidgetsTest, ResetArrowRestoresLinearColorDefault)
{
    gp::math::LinearColor emissive(16.0f, 2.0f, 0.0f, 1.0f);
    const gp::math::LinearColor defaultEmissive(0.0f, 0.0f, 0.0f, 1.0f);
    const auto draw = [&emissive, &defaultEmissive]() -> bool
    {
        return ImGui::ColorEdit("##emissive", emissive, 0, &defaultEmissive);
    };

    (void)runFrame(draw);

    EXPECT_TRUE(click(resetSlotCenter(), draw));
    EXPECT_EQ(emissive, defaultEmissive);
}

TEST_F(ImGuiColorWidgetsTest, SwatchLeavesRoomForResetSlot)
{
    gp::math::LinearColor emissive(0.0f, 0.0f, 0.0f, 1.0f);
    const gp::math::LinearColor defaultEmissive(0.0f, 0.0f, 0.0f, 1.0f);

    (void)runFrame(
        [&emissive, &defaultEmissive]() -> bool
    {
        return ImGui::ColorEdit("##emissive", emissive, 0, &defaultEmissive);
    }
    );

    EXPECT_NEAR(m_widgetMax.x - m_widgetMin.x, kWidgetWidth, 1.0f);
}

}   // namespace gp::imgui::tests
