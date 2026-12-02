// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "ApplicationForward.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "time/TimeTypes.hpp"

namespace gp::editor
{

/// @brief [TEMP] HAL smoke tests wired to keyboard / gamepad shortcuts until real editor tooling replaces them.
/// @details Covers: native message box (`M`), async file picker (`O`), clipboard (`Ctrl+C` / `Ctrl+V`), gamepad
///          rumble on `South` and left-stick window dragging, WASD / mouse / stick polling diagnostics
///          (`editor.LogInput`), and periodic FPS telemetry (`editor.FpsLogInterval`).
/// @param[in,out] app Host application (input, backend, main window).
/// @param[in] timeStats Frame timing metrics.
/// @param[in] isKeyboardCaptured True while the UI owns the keyboard; keyboard shortcuts are then ignored.
void updateSandboxDemos(
    gp::Application& app, const gp::time::FrameTimeStats& timeStats, const bool isKeyboardCaptured
) noexcept;

/// @brief [TEMP] Modal stdin console shell (`F1`) for ad-hoc CVar and command testing without the UI.
/// @note Blocks the frame loop until the user types `resume`, an empty line, or `quit`.
/// @param[in,out] app Host application executing the commands.
void runStdinShell(gp::Application& app) noexcept;

}   // namespace gp::editor
