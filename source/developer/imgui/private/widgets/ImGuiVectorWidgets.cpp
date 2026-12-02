// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiVectorWidgets.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // ImMax, ImFloor, ImLerp.
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "style/ImGuiDesign.hpp"
#include "widgets/ImGuiWidgetPrimitives.hpp"

namespace gp::imgui
{

namespace
{

// The editor reads `&value.x` as a contiguous `T[N]`, exactly like `ImGui::DragFloat3()` does with `float[3]`.
static_assert(sizeof(gp::math::Vector2<gp::Float32>) == 2u * sizeof(gp::Float32));
static_assert(sizeof(gp::math::Vector3<gp::Float32>) == 3u * sizeof(gp::Float32));
static_assert(sizeof(gp::math::Vector4<gp::Float32>) == 4u * sizeof(gp::Float32));
static_assert(sizeof(gp::math::Vector2<gp::Float64>) == 2u * sizeof(gp::Float64));
static_assert(sizeof(gp::math::Vector3<gp::Float64>) == 3u * sizeof(gp::Float64));
static_assert(sizeof(gp::math::Vector4<gp::Float64>) == 4u * sizeof(gp::Float64));

/// @brief Axis tags, indexed by component.
constexpr const char* kAxisNames[4] = { "X", "Y", "Z", "W" };

/// @brief UE5 axis palette: saturated enough to read as a tag at 4 px wide, dark enough not to glow on charcoal.
constexpr ImVec4 kAxisColors[4] = {
    ImVec4(0.86f, 0.25f, 0.22f, 1.0f),   // X red.
    ImVec4(0.42f, 0.71f, 0.20f, 1.0f),   // Y green.
    ImVec4(0.20f, 0.47f, 0.90f, 1.0f),   // Z blue.
    ImVec4(0.55f, 0.55f, 0.58f, 1.0f)    // W grey.
};

/// @brief Maps a component type to its `ImGuiDataType`.
/// @tparam InScalar `gp::Float32` or `gp::Float64`.
/// @return Dear ImGui scalar tag.
template <typename InScalar>
[[nodiscard]] constexpr ImGuiDataType dataTypeOf() noexcept
{
    if constexpr (sizeof(InScalar) == sizeof(gp::Float64))
    {
        return ImGuiDataType_Double;
    }
    else
    {
        return ImGuiDataType_Float;
    }
}

/// @brief Shared implementation behind every `vectorField()` overload.
/// @details Layout per component: `[stripe|  value  ]`, separated by `ItemInnerSpacing.x`. The stripe is drawn after
///          the drag box over its left edge; the box's left frame padding is widened by the stripe width so the
///          centered value never sits under it.
/// @tparam InScalar Component type.
/// @param[in] label Widget label and ID.
/// @param[in,out] components Contiguous components edited in place.
/// @param[in] componentCount Number of components (2 to 4).
/// @param[in] speed Drag speed.
/// @param[in] minValueIn Lower clamp.
/// @param[in] maxValueIn Upper clamp.
/// @param[in] format Component display format.
/// @param[in] flags Slider flags forwarded to each component.
/// @param[in] resetComponents Default components, or `nullptr`.
/// @return True if any component changed.
template <typename InScalar>
[[nodiscard]] bool drawVectorField(
    const char* const label,
    InScalar* const components,
    const gp::Int32 componentCount,
    const gp::Float32 speed,
    const gp::Float64 minValueIn,
    const gp::Float64 maxValueIn,
    const char* const format,
    const ImGuiSliderFlags flags,
    const InScalar* const resetComponents
) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 spacing = style.ItemInnerSpacing.x;
    const gp::Float32 valueWidth = detail::calcValueAreaWidth(resetComponents != nullptr);
    // ImGui floors item widths, so boxes get the floored share and the last one absorbs the remainder: the row ends
    // on the exact same pixel as a color swatch or any other full-width widget in the column.
    const gp::Float32 boxesWidth = valueWidth - spacing * static_cast<gp::Float32>(componentCount - 1);
    const gp::Float32 boxWidth = ImMax(1.0f, ImFloor(boxesWidth / static_cast<gp::Float32>(componentCount)));
    const gp::Float32 lastBoxWidth = ImMax(1.0f, boxesWidth - boxWidth * static_cast<gp::Float32>(componentCount - 1));
    const gp::Float32 stripeWidth = ImMax(3.0f, ImFloor(ImGui::GetFrameHeight() * 0.15f));
    const InScalar minValue = static_cast<InScalar>(minValueIn);
    const InScalar maxValue = static_cast<InScalar>(maxValueIn);

    ImGui::PushID(label);
    ImGui::BeginGroup();

    bool isChanged = false;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x + stripeWidth, style.FramePadding.y));
    for (gp::Int32 index = 0; index < componentCount; ++index)
    {
        if (index > 0)
        {
            ImGui::SameLine(0.0f, spacing);
        }
        ImGui::PushID(index);
        ImGui::SetNextItemWidth(index + 1 == componentCount ? lastBoxWidth : boxWidth);
        // Mono face: fixed-advance digits keep X/Y/Z columns of numbers aligned while scrubbing.
        pushThemeFont(FontRole::Mono);
        isChanged |= ImGui::DragScalar(
            "##value", dataTypeOf<InScalar>(), &components[index], speed, &minValue, &maxValue, format, flags
        );
        popThemeFont();

        // Active/hovered boxes brighten their stripe, the only feedback UE5 gives besides the frame tint.
        const bool isHot = ImGui::IsItemActive() || ImGui::IsItemHovered();
        const ImVec4 axisColor = kAxisColors[index];
        const ImVec4 stripeColor = isHot ? ImLerp(axisColor, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.25f) : axisColor;
        ImGui::SetItemTooltip("%s", kAxisNames[index]);

        const ImVec2 boxMin = ImGui::GetItemRectMin();
        const ImVec2 boxMax = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled(
            boxMin,
            ImVec2(boxMin.x + stripeWidth, boxMax.y),
            ImGui::GetColorU32(stripeColor),
            style.FrameRounding,
            ImDrawFlags_RoundLeft
        );
        ImGui::PopID();
    }
    ImGui::PopStyleVar();

    if (resetComponents != nullptr)
    {
        bool isDifferent = false;
        for (gp::Int32 index = 0; index < componentCount; ++index)
        {
            // Exact compare on purpose: "is default" means bit-identical to the default, as in UE5.
            isDifferent |= components[index] != resetComponents[index];
        }

        ImGui::SameLine(0.0f, spacing);
        if (detail::resetToDefaultButton(isDifferent))
        {
            for (gp::Int32 index = 0; index < componentCount; ++index)
            {
                components[index] = resetComponents[index];
            }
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

bool DragVector(
    const char* const label,
    gp::math::Vector2<gp::Float32>& value,
    const gp::Float32 speed,
    const gp::Float64 minValue,
    const gp::Float64 maxValue,
    const char* const format,
    const ImGuiSliderFlags flags,
    const gp::math::Vector2<gp::Float32>* const resetValue
) noexcept
{
    return gp::imgui::drawVectorField(
        label, &value.x, 2, speed, minValue, maxValue, format, flags, resetValue != nullptr ? &resetValue->x : nullptr
    );
}

bool DragVector(
    const char* const label,
    gp::math::Vector2<gp::Float64>& value,
    const gp::Float32 speed,
    const gp::Float64 minValue,
    const gp::Float64 maxValue,
    const char* const format,
    const ImGuiSliderFlags flags,
    const gp::math::Vector2<gp::Float64>* const resetValue
) noexcept
{
    return gp::imgui::drawVectorField(
        label, &value.x, 2, speed, minValue, maxValue, format, flags, resetValue != nullptr ? &resetValue->x : nullptr
    );
}

bool DragVector(
    const char* const label,
    gp::math::Vector3<gp::Float32>& value,
    const gp::Float32 speed,
    const gp::Float64 minValue,
    const gp::Float64 maxValue,
    const char* const format,
    const ImGuiSliderFlags flags,
    const gp::math::Vector3<gp::Float32>* const resetValue
) noexcept
{
    return gp::imgui::drawVectorField(
        label, &value.x, 3, speed, minValue, maxValue, format, flags, resetValue != nullptr ? &resetValue->x : nullptr
    );
}

bool DragVector(
    const char* const label,
    gp::math::Vector3<gp::Float64>& value,
    const gp::Float32 speed,
    const gp::Float64 minValue,
    const gp::Float64 maxValue,
    const char* const format,
    const ImGuiSliderFlags flags,
    const gp::math::Vector3<gp::Float64>* const resetValue
) noexcept
{
    return gp::imgui::drawVectorField(
        label, &value.x, 3, speed, minValue, maxValue, format, flags, resetValue != nullptr ? &resetValue->x : nullptr
    );
}

bool DragVector(
    const char* const label,
    gp::math::Vector4<gp::Float32>& value,
    const gp::Float32 speed,
    const gp::Float64 minValue,
    const gp::Float64 maxValue,
    const char* const format,
    const ImGuiSliderFlags flags,
    const gp::math::Vector4<gp::Float32>* const resetValue
) noexcept
{
    return gp::imgui::drawVectorField(
        label, &value.x, 4, speed, minValue, maxValue, format, flags, resetValue != nullptr ? &resetValue->x : nullptr
    );
}

bool DragVector(
    const char* const label,
    gp::math::Vector4<gp::Float64>& value,
    const gp::Float32 speed,
    const gp::Float64 minValue,
    const gp::Float64 maxValue,
    const char* const format,
    const ImGuiSliderFlags flags,
    const gp::math::Vector4<gp::Float64>* const resetValue
) noexcept
{
    return gp::imgui::drawVectorField(
        label, &value.x, 4, speed, minValue, maxValue, format, flags, resetValue != nullptr ? &resetValue->x : nullptr
    );
}
}   // namespace ImGui
