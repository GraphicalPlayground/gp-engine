// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"
#include "ImGuiForward.hpp"

namespace gp::imgui
{

/// @brief Visual theme applied by `ImGuiLayer::initialize()` or `applyTheme()`.
enum class ImGuiTheme : gp::UInt8
{
    Dark = 0,
    Light,
    Classic,
    Modern
};

/// @brief Applies a theme to @p style.
/// @details `Dark`, `Light` and `Classic` are Dear ImGui's stock palettes and only rewrite colors, keeping every size
///          the caller tuned. `Modern` is the engine's editor look (Unreal Engine 5 / REDengine / Anvil inspired): a
///          strictly neutral layered palette, near-black recessed inputs, dark carved hairlines, square panels cut out
///          of a dock background by 3 px gaps, one accent color for selection, and dense metrics (22 px controls, 14 px
///          base font meant for `addThemeFont()`'s Mona Sans). It resets sizes to their unscaled values,
///          so apply it before `ImGuiLayer` snapshots the style (i.e. before the first `beginFrame()`), or call
///          `ImGuiLayer::rebaseStyle()` afterwards.
/// @note Needs no ImGui context: it operates on @p style only.
/// @param[in] theme Theme to apply.
/// @param[in,out] style Style to modify (usually `ImGui::GetStyle()`).
GP_IMGUI_API void applyTheme(const ImGuiTheme theme, ImGuiStyle& style) noexcept;

/// @brief Re-tints every accent-driven color slot of @p style (check marks, slider grabs, active buttons and headers,
///        selected-tab overline, text selection, navigation cursor, docking preview, plots, links).
/// @details Neutral surfaces (backgrounds, frames, borders, text) are left untouched, so an accent picker can live-edit
///          the color without destroying the rest of the theme. `ImGui::GetStyle().Colors[ImGuiCol_CheckMark]` always
///          holds the current accent after this call.
/// @param[in] accent Opaque accent color (`w` is ignored).
/// @param[in,out] style Style to modify.
GP_IMGUI_API void applyAccentColor(const ImVec4& accent, ImGuiStyle& style) noexcept;

}   // namespace gp::imgui
