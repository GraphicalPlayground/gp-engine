// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"

// Engine widgets extend `namespace ImGui` with Dear ImGui's naming; see `widgets/ImGuiVectorWidgets.hpp`.
namespace ImGui
{

/// @brief Opens a two-column "details panel" grid (label column, value column) separated by a draggable splitter, as
///        in a typical editor details panel. Every widget placed after `PropertyRow()` fills the value column.
/// @details Both columns stretch proportionally, so the split holds at any panel width and DPI: a fixed-pixel label
///          column would swallow the whole value column in a narrow docked panel.
/// @note Pair with `EndPropertyGrid()` only when this returns true (the `BeginTable()` / `EndTable()` contract).
/// @param[in] strId Unique table ID.
/// @param[in] labelRatio Initial share of the width given to labels, in `(0, 1)`.
/// @return True if the grid is visible.
[[nodiscard]] GP_IMGUI_API bool BeginPropertyGrid(const char* strId, gp::Float32 labelRatio = 0.4f) noexcept;

/// @brief Closes a grid opened by a successful `BeginPropertyGrid()`.
GP_IMGUI_API void EndPropertyGrid() noexcept;

/// @brief Starts a property row: dimmed, frame-aligned label in the left column, then makes the next widget span the
///        full value column.
/// @param[in] label Row label (display only, not used as an ID).
GP_IMGUI_API void PropertyRow(const char* label) noexcept;

}   // namespace ImGui
