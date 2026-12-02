// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"
#include "ImGuiForward.hpp"
#include "maths/color/ColorForward.hpp"

// Engine widgets extend `namespace ImGui` with Dear ImGui's naming; see `widgets/ImGuiVectorWidgets.hpp`.
namespace ImGui
{

/// @brief Draws an Unreal Engine 5 style color field for an 8-bit sRGB `Color`: a full-width swatch (left half
///        opaque, right half over a checkerboard to reveal alpha) that opens a picker popup when clicked, followed by
///        an optional "reset to default" arrow and the visible part of @p label.
/// @details The picker shows a hue bar, alpha bar and RGB / HSV / hex inputs displayed as `0..255`. Edits are
///          quantized back to 8 bits with round-to-nearest, so reopening the picker never drifts the value.
/// @note Main thread, inside an ImGui frame.
/// @param[in] label Widget label and ID (`"##id"` hides the text).
/// @param[in,out] value Color edited in place.
/// @param[in] flags `ImGuiColorEditFlags_*` applied to the swatch and picker (e.g. `NoAlpha`).
/// @param[in] resetValue Default value enabling the reset arrow, or `nullptr` for none.
/// @return True on any frame the value was modified (picker or reset).
GP_IMGUI_API bool ColorEdit(
    const char* label,
    gp::math::Color& value,
    ImGuiColorEditFlags flags = 0,
    const gp::math::Color* resetValue = nullptr
) noexcept;

/// @brief Draws an Unreal Engine 5 style color field for a linear, HDR-capable `LinearColor`.
/// @details Identical layout to the `Color` overload. The swatch is sRGB-encoded for display (linear values would
///          look too dark) and tagged "HDR" when any channel exceeds `1.0`. The picker edits raw linear floats with
///          the `0..1` limit lifted on its inputs, so emissive intensities can be typed directly.
/// @note Dear ImGui's picker gradients are not color managed: the saturation/value square previews linear values as
///       if they were sRGB. Typed values are exact; only the gradient preview is approximate.
/// @param[in] label Widget label and ID (`"##id"` hides the text).
/// @param[in,out] value Color edited in place.
/// @param[in] flags `ImGuiColorEditFlags_*` applied to the swatch and picker (e.g. `NoAlpha`).
/// @param[in] resetValue Default value enabling the reset arrow, or `nullptr` for none.
/// @return True on any frame the value was modified (picker or reset).
GP_IMGUI_API bool ColorEdit(
    const char* label,
    gp::math::LinearColor& value,
    ImGuiColorEditFlags flags = 0,
    const gp::math::LinearColor* resetValue = nullptr
) noexcept;

}   // namespace ImGui
