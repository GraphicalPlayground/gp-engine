// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep

namespace gp::imgui::detail
{

/// @brief Computes the width left for a widget's value area once the optional reset slot is reserved.
/// @details The reset slot is reserved whenever a default exists, even while the value matches it, so rows never
///          jump horizontally the moment the arrow appears (the same fixed gutter UE5's Details view keeps).
/// @param[in] hasResetSlot True when the widget was given a default value.
/// @return Width in pixels for the value area (at least 1 px).
[[nodiscard]] gp::Float32 calcValueAreaWidth(const bool hasResetSlot) noexcept;

/// @brief Renders the visible part of @p label after the widget, as stock widgets do (`"Value##id"` shows "Value",
///        `"##id"` shows nothing).
/// @note Call inside the widget's group so the label is part of its item rectangle.
/// @param[in] label Widget label.
void renderTrailingLabel(const char* label) noexcept;

/// @brief Draws the UE5-style "reset to default" circular arrow in a square, frame-height slot.
/// @details When @p isDifferent is false the slot is an empty `Dummy()` keeping the layout stable. Otherwise an
///          invisible button hosts a hand-drawn counter-clockwise arrow (no icon font dependency), tinted with the
///          theme accent while hovered.
/// @param[in] isDifferent True when the current value differs from its default.
/// @return True on the frame the arrow is clicked.
[[nodiscard]] bool resetToDefaultButton(const bool isDifferent) noexcept;

}   // namespace gp::imgui::detail
