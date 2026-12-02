// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiColorWidgets.hpp"
#include "imgui.h"
#include "maths/color/Color.hpp"
#include "maths/color/LinearColor.hpp"
#include "widgets/ImGuiColorConversion.hpp"
#include "widgets/ImGuiWidgetPrimitives.hpp"

namespace gp::imgui
{

namespace
{

/// @brief Picker options common to both overloads: hue bar + alpha bar + every numeric display, large side preview.
constexpr ImGuiColorEditFlags kPickerFlags = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf |
                                             ImGuiColorEditFlags_PickerHueBar | ImGuiColorEditFlags_DisplayRGB |
                                             ImGuiColorEditFlags_DisplayHSV | ImGuiColorEditFlags_DisplayHex;

/// @brief Shared implementation behind both `colorField()` overloads.
/// @details Layout: `[ swatch ............ ][reset]`. Clicking the swatch opens a popup scoped under @p id; the popup
///          edits a float copy of the value which is converted back only when the picker reports a change.
/// @tparam InColor `Color` or `LinearColor`.
/// @param[in] label Widget label and ID.
/// @param[in,out] value Color edited in place.
/// @param[in] resetValue Default value, or `nullptr`.
/// @param[in] swatchColor Display-referred color drawn in the swatch.
/// @param[in] pickerFlags Caller flags plus the overload's data-type flags (data type, HDR).
/// @param[in] isHdr True to overlay the "HDR" tag on the swatch.
/// @param[in] toEditable Converts @p value to the picker's float representation.
/// @param[in] fromEditable Converts the picker's floats back to @p value's type.
/// @return True if the value changed.
template <typename InColor>
[[nodiscard]] bool drawColorField(
    const char* const label,
    InColor& value,
    const InColor* const resetValue,
    const ImVec4& swatchColor,
    const ImGuiColorEditFlags pickerFlags,
    const bool isHdr,
    ImVec4 (*const toEditable)(const InColor&) noexcept,
    InColor (*const fromEditable)(const ImVec4&) noexcept
) noexcept
{
    // Resolved before BeginGroup() so a pending SetNextItemWidth() is measured from the row's start.
    const ImVec2 swatchSize(detail::calcValueAreaWidth(resetValue != nullptr), ImGui::GetFrameHeight());
    ImGui::PushID(label);
    ImGui::BeginGroup();

    bool isChanged = false;
    if (ImGui::ColorButton("##swatch", swatchColor, ImGuiColorEditFlags_AlphaPreviewHalf | pickerFlags, swatchSize))
    {
        ImGui::OpenPopup("##picker");
    }

    if (isHdr)
    {
        // Contrasting tag in the swatch's right half (always drawn over the checkerboard, so it stays legible).
        const ImVec2 swatchMax = ImGui::GetItemRectMax();
        const ImVec2 textSize = ImGui::CalcTextSize("HDR");
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImVec2 textPos(
            swatchMax.x - textSize.x - style.FramePadding.x, swatchMax.y - style.FramePadding.y - textSize.y
        );
        ImDrawList* const drawList = ImGui::GetWindowDrawList();
        drawList->AddText(ImVec2(textPos.x + 1.0f, textPos.y + 1.0f), IM_COL32(0, 0, 0, 200), "HDR");
        drawList->AddText(textPos, IM_COL32(255, 255, 255, 255), "HDR");
    }

    if (ImGui::BeginPopup("##picker"))
    {
        ImVec4 editable = toEditable(value);
        if (ImGui::ColorPicker4("##picker", &editable.x, kPickerFlags | pickerFlags))
        {
            value = fromEditable(editable);
            isChanged = true;
        }
        ImGui::EndPopup();
    }

    if (resetValue != nullptr)
    {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (detail::resetToDefaultButton(value != *resetValue))
        {
            value = *resetValue;
            isChanged = true;
        }
    }

    detail::renderTrailingLabel(label);
    ImGui::EndGroup();
    ImGui::PopID();
    return isChanged;
}

}   // namespace

}   // namespace gp::imgui

namespace ImGui
{

bool ColorEdit(
    const char* const label,
    gp::math::Color& value,
    const ImGuiColorEditFlags flags,
    const gp::math::Color* const resetValue
) noexcept
{
    return gp::imgui::drawColorField<gp::math::Color>(
        label,
        value,
        resetValue,
        gp::imgui::toImVec4(value),
        flags | ImGuiColorEditFlags_Uint8,
        false,
        &gp::imgui::toImVec4,
        &gp::imgui::toColor
    );
}

bool ColorEdit(
    const char* const label,
    gp::math::LinearColor& value,
    const ImGuiColorEditFlags flags,
    const gp::math::LinearColor* const resetValue
) noexcept
{
    const bool isHdr = value.r > 1.0f || value.g > 1.0f || value.b > 1.0f;
    return gp::imgui::drawColorField<gp::math::LinearColor>(
        label,
        value,
        resetValue,
        gp::imgui::toDisplayImVec4(value),
        flags | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR,
        isHdr,
        &gp::imgui::toImVec4,
        &gp::imgui::toLinearColor
    );
}

}   // namespace ImGui
