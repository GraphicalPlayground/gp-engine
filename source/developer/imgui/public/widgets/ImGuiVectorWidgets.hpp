// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"
#include "ImGuiForward.hpp"
#include "maths/MathForward.hpp"

// Deconstructive note: engine widgets extend `namespace ImGui` (the pattern of Dear ImGui's own `imgui_stdlib.h`), so
// tools call `ImGui::DragVector()` next to `ImGui::DragFloat()` with one API style. They follow Dear ImGui's naming
// (PascalCase functions, `label` IDs, positional `speed / min / max / format / flags`) instead of the engine's
// camelCase convention, because call-site consistency with the surrounding ImGui code is the point.
namespace ImGui
{

/// @brief Draws an Unreal Engine 5 style vector field: one drag box per component, each tagged with an axis-colored
///        stripe (X red, Y green, Z blue, W grey), followed by an optional "reset to default" arrow.
/// @details Mirrors `DragFloat3()`: the boxes fill the current item width, the visible part of @p label is drawn
///          after them, drag scrubs (Shift 10x, Alt 0.1x), double-click or Ctrl+click types, and hovering a box names
///          its axis. When @p resetValue is non-null a square gutter is reserved at the right edge; it shows the arrow
///          only while the value differs from the default, so rows never shift.
/// @note Main thread, inside an ImGui frame.
/// @param[in] label Widget label and ID (`"##id"` hides the text, as in a property grid).
/// @param[in,out] value Vector edited in place.
/// @param[in] speed Value change per pixel of mouse drag.
/// @param[in] minValue Lower clamp. Clamping is enabled only when `minValue < maxValue`.
/// @param[in] maxValue Upper clamp.
/// @param[in] format `printf` format of each component (e.g. `"%.1f cm"`).
/// @param[in] flags `ImGuiSliderFlags_*` forwarded to every component (e.g. `AlwaysClamp`, `Logarithmic`).
/// @param[in] resetValue Default value enabling the reset arrow, or `nullptr` for none.
/// @return True on any frame the value was modified (drag, typed input or reset).
GP_IMGUI_API bool DragVector(
    const char* label,
    gp::math::Vector2<gp::Float32>& value,
    gp::Float32 speed = 1.0f,
    gp::Float64 minValue = 0.0,
    gp::Float64 maxValue = 0.0,
    const char* format = "%.3f",
    ImGuiSliderFlags flags = 0,
    const gp::math::Vector2<gp::Float32>* resetValue = nullptr
) noexcept;

// clang-format off
/// @copydoc DragVector(const char*, gp::math::Vector2<gp::Float32>&, gp::Float32, gp::Float64, gp::Float64, const char*, ImGuiSliderFlags, const gp::math::Vector2<gp::Float32>*)
// clang-format on
GP_IMGUI_API bool DragVector(
    const char* label,
    gp::math::Vector2<gp::Float64>& value,
    gp::Float32 speed = 1.0f,
    gp::Float64 minValue = 0.0,
    gp::Float64 maxValue = 0.0,
    const char* format = "%.3f",
    ImGuiSliderFlags flags = 0,
    const gp::math::Vector2<gp::Float64>* resetValue = nullptr
) noexcept;

// clang-format off
/// @copydoc DragVector(const char*, gp::math::Vector2<gp::Float32>&, gp::Float32, gp::Float64, gp::Float64, const char*, ImGuiSliderFlags, const gp::math::Vector2<gp::Float32>*)
// clang-format on
GP_IMGUI_API bool DragVector(
    const char* label,
    gp::math::Vector3<gp::Float32>& value,
    gp::Float32 speed = 1.0f,
    gp::Float64 minValue = 0.0,
    gp::Float64 maxValue = 0.0,
    const char* format = "%.3f",
    ImGuiSliderFlags flags = 0,
    const gp::math::Vector3<gp::Float32>* resetValue = nullptr
) noexcept;

// clang-format off
/// @copydoc DragVector(const char*, gp::math::Vector2<gp::Float32>&, gp::Float32, gp::Float64, gp::Float64, const char*, ImGuiSliderFlags, const gp::math::Vector2<gp::Float32>*)
// clang-format on
GP_IMGUI_API bool DragVector(
    const char* label,
    gp::math::Vector3<gp::Float64>& value,
    gp::Float32 speed = 1.0f,
    gp::Float64 minValue = 0.0,
    gp::Float64 maxValue = 0.0,
    const char* format = "%.3f",
    ImGuiSliderFlags flags = 0,
    const gp::math::Vector3<gp::Float64>* resetValue = nullptr
) noexcept;

// clang-format off
/// @copydoc DragVector(const char*, gp::math::Vector2<gp::Float32>&, gp::Float32, gp::Float64, gp::Float64, const char*, ImGuiSliderFlags, const gp::math::Vector2<gp::Float32>*)
// clang-format on
GP_IMGUI_API bool DragVector(
    const char* label,
    gp::math::Vector4<gp::Float32>& value,
    gp::Float32 speed = 1.0f,
    gp::Float64 minValue = 0.0,
    gp::Float64 maxValue = 0.0,
    const char* format = "%.3f",
    ImGuiSliderFlags flags = 0,
    const gp::math::Vector4<gp::Float32>* resetValue = nullptr
) noexcept;

// clang-format off
/// @copydoc DragVector(const char*, gp::math::Vector2<gp::Float32>&, gp::Float32, gp::Float64, gp::Float64, const char*, ImGuiSliderFlags, const gp::math::Vector2<gp::Float32>*)
// clang-format on
GP_IMGUI_API bool DragVector(
    const char* label,
    gp::math::Vector4<gp::Float64>& value,
    gp::Float32 speed = 1.0f,
    gp::Float64 minValue = 0.0,
    gp::Float64 maxValue = 0.0,
    const char* format = "%.3f",
    ImGuiSliderFlags flags = 0,
    const gp::math::Vector4<gp::Float64>* resetValue = nullptr
) noexcept;

}   // namespace ImGui
