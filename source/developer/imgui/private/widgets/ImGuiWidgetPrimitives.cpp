// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiWidgetPrimitives.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // ImMax, ImFloor, IM_PI, FindRenderedTextEnd, TextEx.

namespace gp::imgui::detail
{

gp::Float32 calcValueAreaWidth(const bool hasResetSlot) noexcept
{
    const gp::Float32 fullWidth = ImGui::CalcItemWidth();
    const gp::Float32 resetWidth = hasResetSlot ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
    return ImMax(fullWidth - resetWidth, 1.0f);
}

void renderTrailingLabel(const char* const label) noexcept
{
    const char* const labelEnd = ImGui::FindRenderedTextEnd(label);
    if (labelEnd == label)
    {
        return;
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextEx(label, labelEnd);
}

bool resetToDefaultButton(const bool isDifferent) noexcept
{
    const gp::Float32 size = ImGui::GetFrameHeight();
    if (!isDifferent)
    {
        ImGui::Dummy(ImVec2(size, size));
        return false;
    }

    const bool isPressed = ImGui::InvisibleButton("##reset", ImVec2(size, size));
    const bool isHovered = ImGui::IsItemHovered();
    ImGui::SetItemTooltip("Reset to Default");

    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 center(rectMin.x + size * 0.5f, rectMin.y + size * 0.5f);
    const gp::Float32 radius = ImFloor(size * 0.22f) + 0.5f;   // Half-pixel offset keeps the 1.5 px stroke crisp.
    const gp::Float32 thickness = ImMax(1.5f, size * 0.06f);
    const ImU32 color = ImGui::GetColorU32(isHovered ? ImGuiCol_CheckMark : ImGuiCol_Text);
    ImDrawList* const drawList = ImGui::GetWindowDrawList();

    // Deconstructive note: with +Y down, decreasing angles sweep counter-clockwise on screen. The arc runs from 9
    // o'clock through 6 and 3 o'clock to 12, leaving the top-left quadrant open, then an arrowhead points left at 12.
    drawList->PathArcTo(center, radius, IM_PI, -IM_PI * 0.5f, 16);
    drawList->PathStroke(color, thickness);

    const gp::Float32 head = radius * 0.65f;
    const ImVec2 tip(center.x - radius - head * 0.6f, center.y - radius);
    drawList->AddTriangleFilled(
        tip,
        ImVec2(center.x - radius + head * 0.6f, center.y - radius - head),
        ImVec2(center.x - radius + head * 0.6f, center.y - radius + head),
        color
    );
    return isPressed;
}

}   // namespace gp::imgui::detail
