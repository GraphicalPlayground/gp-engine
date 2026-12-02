// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiVectorWidgets.hpp"
#include "imgui.h"
#include "ImGuiWidgetTestHarness.hpp"
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include <gtest/gtest.h>

namespace gp::imgui::tests
{

namespace
{

using ImGuiVectorWidgetsTest = ImGuiWidgetTest;

}   // namespace

TEST_F(ImGuiVectorWidgetsTest, EveryOverloadIsIdleWithoutInput)
{
    gp::math::Vector2<gp::Float32> v2f(1.0f, 2.0f);
    gp::math::Vector2<gp::Float64> v2d(1.0, 2.0);
    gp::math::Vector3<gp::Float32> v3f(1.0f, 2.0f, 3.0f);
    gp::math::Vector3<gp::Float64> v3d(1.0, 2.0, 3.0);
    gp::math::Vector4<gp::Float32> v4f(1.0f, 2.0f, 3.0f, 4.0f);
    gp::math::Vector4<gp::Float64> v4d(1.0, 2.0, 3.0, 4.0);

    const bool isChanged = runFrame(
        [&v2f, &v2d, &v3f, &v3d, &v4f, &v4d]() -> bool
    {
        bool changed = ImGui::DragVector("##v2f", v2f);
        changed |= ImGui::DragVector("##v2d", v2d);
        changed |= ImGui::DragVector("##v3f", v3f);
        changed |= ImGui::DragVector("##v3d", v3d);
        changed |= ImGui::DragVector("##v4f", v4f);
        changed |= ImGui::DragVector("##v4d", v4d);
        return changed;
    }
    );

    EXPECT_FALSE(isChanged);
    EXPECT_FLOAT_EQ(v3f.z, 3.0f);
    EXPECT_DOUBLE_EQ(v4d.w, 4.0);
}

TEST_F(ImGuiVectorWidgetsTest, WidgetFillsItemWidth)
{
    gp::math::Vector3<gp::Float32> value(0.0f, 0.0f, 0.0f);
    const gp::math::Vector3<gp::Float32> defaultValue(0.0f, 0.0f, 0.0f);

    (void)runFrame(
        [&value, &defaultValue]() -> bool
    {
        return ImGui::DragVector("##v", value, 1.0f, 0.0, 0.0, "%.3f", 0, &defaultValue);
    }
    );

    // The reset gutter is reserved even while the value is default, so the row width never changes.
    EXPECT_NEAR(m_widgetMax.x - m_widgetMin.x, kWidgetWidth, 1.0f);
}

TEST_F(ImGuiVectorWidgetsTest, VisibleLabelIsDrawnAfterFieldLikeStockWidgets)
{
    gp::math::Vector2<gp::Float32> value(0.0f, 0.0f);

    (void)runFrame(
        [&value]() -> bool
    {
        return ImGui::DragVector("Position##v", value);
    }
    );

    // As with `DragFloat2()`, the item width covers the fields only; the "Position" text extends past it.
    const gp::Float32 expectedWidth =
        kWidgetWidth + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Position").x;
    EXPECT_NEAR(m_widgetMax.x - m_widgetMin.x, expectedWidth, 1.0f);
}

TEST_F(ImGuiVectorWidgetsTest, DraggingXOnlyChangesX)
{
    gp::math::Vector3<gp::Float32> value(0.0f, 0.0f, 0.0f);
    const auto draw = [&value]() -> bool
    {
        return ImGui::DragVector("##v", value, 1.0f);
    };

    (void)runFrame(draw);
    const ImVec2 start(m_widgetMin.x + 30.0f, rowCenterY());

    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(start.x, start.y);
    bool isChanged = runFrame(draw);
    io.AddMouseButtonEvent(0, true);
    isChanged |= runFrame(draw);
    io.AddMousePosEvent(start.x + 40.0f, start.y);
    isChanged |= runFrame(draw);
    io.AddMouseButtonEvent(0, false);
    isChanged |= runFrame(draw);

    EXPECT_TRUE(isChanged);
    EXPECT_GT(value.x, 0.0f);
    EXPECT_FLOAT_EQ(value.y, 0.0f);
    EXPECT_FLOAT_EQ(value.z, 0.0f);
}

TEST_F(ImGuiVectorWidgetsTest, DragRespectsClampRange)
{
    gp::math::Vector2<gp::Float64> value(0.5, 0.5);
    const auto draw = [&value]() -> bool
    {
        return ImGui::DragVector("##v", value, 1.0f, 0.0, 1.0);
    };

    (void)runFrame(draw);
    const ImVec2 start(m_widgetMin.x + 30.0f, rowCenterY());

    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(start.x, start.y);
    (void)runFrame(draw);
    io.AddMouseButtonEvent(0, true);
    (void)runFrame(draw);
    io.AddMousePosEvent(start.x + 100.0f, start.y);
    (void)runFrame(draw);
    io.AddMouseButtonEvent(0, false);
    (void)runFrame(draw);

    EXPECT_DOUBLE_EQ(value.x, 1.0);
    EXPECT_DOUBLE_EQ(value.y, 0.5);
}

TEST_F(ImGuiVectorWidgetsTest, ResetArrowRestoresDefault)
{
    gp::math::Vector3<gp::Float32> scale(2.0f, 3.0f, 4.0f);
    const gp::math::Vector3<gp::Float32> defaultScale(1.0f, 1.0f, 1.0f);
    const auto draw = [&scale, &defaultScale]() -> bool
    {
        return ImGui::DragVector("##scale", scale, 1.0f, 0.0, 0.0, "%.3f", 0, &defaultScale);
    };

    (void)runFrame(draw);
    const bool isChanged = click(resetSlotCenter(), draw);

    EXPECT_TRUE(isChanged);
    EXPECT_FLOAT_EQ(scale.x, 1.0f);
    EXPECT_FLOAT_EQ(scale.y, 1.0f);
    EXPECT_FLOAT_EQ(scale.z, 1.0f);
}

TEST_F(ImGuiVectorWidgetsTest, ResetSlotIsInertAtDefault)
{
    gp::math::Vector4<gp::Float32> value(0.0f, 1.0f, 0.0f, 0.0f);
    const gp::math::Vector4<gp::Float32> defaultValue(0.0f, 1.0f, 0.0f, 0.0f);
    const auto draw = [&value, &defaultValue]() -> bool
    {
        return ImGui::DragVector("##plane", value, 1.0f, 0.0, 0.0, "%.3f", 0, &defaultValue);
    };

    (void)runFrame(draw);

    EXPECT_FALSE(click(resetSlotCenter(), draw));
    EXPECT_FLOAT_EQ(value.y, 1.0f);
}

}   // namespace gp::imgui::tests
