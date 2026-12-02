// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"
#include "ImGuiForward.hpp"

namespace gp::imgui
{

/// @brief Glyphs drawn by `ImGui::ToolbarButton()` with draw-list primitives (no icon font dependency).
enum class ToolbarIcon : gp::UInt8
{
    None = 0,
    Play,
    Pause,
    Stop,
    StepForward
};

/// @brief Visual weight of `ImGui::ActionButton()`.
enum class ButtonVariant : gp::UInt8
{
    /// @brief Raised neutral button for ordinary actions.
    Default = 0,

    /// @brief Accent-filled button for the one main action of a panel.
    Primary,

    /// @brief Red-filled button for destructive actions.
    Danger,

    /// @brief No fill at rest; a hover/press wash only. For secondary actions inside dense rows.
    Ghost
};

}   // namespace gp::imgui

// Engine widgets extend `namespace ImGui` with Dear ImGui's naming; see `widgets/ImGuiVectorWidgets.hpp`.
namespace ImGui
{

/// @brief Draws a UE5 Details-style category bar: a full-width, square, slightly raised band that collapses the
///        properties below it.
/// @details Fully custom-drawn (it no longer wraps `CollapsingHeader()`): the table-header surface fades toward the
///          hover color, the chevron rotates between collapsed and expanded over `motion::kExpand`, and the title is
///          set in the Heading font. The open state lives in the window's `ImGuiStorage`, keyed by @p label, so it
///          needs no tree push/pop: the caller simply skips the content while this returns false.
/// @param[in] label Header text and ID.
/// @param[in] isDefaultOpen True to start open the first time the category is shown.
/// @return True while the category is open.
[[nodiscard]] GP_IMGUI_API bool SectionHeader(const char* label, bool isDefaultOpen = true) noexcept;

/// @brief Draws a flat toolbar button: transparent at rest, raised on hover, accent-tinted while @p isToggled.
/// @details Hover and toggle states cross-fade over `motion::kHover`. With an icon the button is a square, frame-height
///          slot holding a hand-drawn glyph (Play is drawn green
///          and Stop red, as in UE5's play-in-editor controls); the visible part of @p label follows the glyph. With
///          `ToolbarIcon::None` it is a compact text button. Toggled buttons also get a 2 px accent underline, the
///          mode-indicator idiom of REDengine and Anvil toolbars.
/// @param[in] label Button label and ID (`"##id"` for an icon-only button).
/// @param[in] icon Glyph drawn before the label.
/// @param[in] isToggled True to draw the button in its "on" state.
/// @param[in] tooltip Hover tooltip, or `nullptr` for none.
/// @return True on the frame the button is clicked.
[[nodiscard]] GP_IMGUI_API bool ToolbarButton(
    const char* label,
    gp::imgui::ToolbarIcon icon = gp::imgui::ToolbarIcon::None,
    bool isToggled = false,
    const char* tooltip = nullptr
) noexcept;

/// @brief Draws a 1 px vertical divider between toolbar button groups and keeps the cursor on the same line.
GP_IMGUI_API void ToolbarSeparator() noexcept;

/// @brief Draws a search field: magnifier glyph inside the recessed frame and a clear button once text is typed.
/// @details Fills the current item width. Clicking the clear button empties @p buffer and counts as a change.
/// @param[in] label Widget ID (only `"##id"` labels make sense; nothing is rendered for it).
/// @param[in,out] buffer NUL-terminated UTF-8 query edited in place.
/// @param[in] bufferSize Capacity of @p buffer in bytes, terminator included.
/// @param[in] hint Placeholder shown while @p buffer is empty.
/// @return True on any frame the query changed (typed or cleared).
GP_IMGUI_API bool
    SearchBox(const char* label, char* buffer, gp::USize bufferSize, const char* hint = "Search") noexcept;

/// @brief Draws an animated button that replaces `ImGui::Button()` in editor UIs.
/// @details Stock buttons snap between three flat colors. This one cross-fades fill and border over `motion::kHover` /
///          `motion::kPress`, centers its label in the Label font, and shows an accent focus ring for keyboard
///          navigation. Layout contract matches `Button()`: a zero @p size component auto-fits (width: label plus
///          padding, height: frame height), a negative one fills the remaining space.
/// @param[in] label Button label and ID (`"Text##id"` hides the suffix).
/// @param[in] variant Visual weight.
/// @param[in] width Requested width in pixels (0 = fit the label, negative = fill the remaining width).
/// @param[in] height Requested height in pixels (0 = frame height).
/// @return True on the frame the button is clicked.
[[nodiscard]] GP_IMGUI_API bool ActionButton(
    const char* label,
    gp::imgui::ButtonVariant variant = gp::imgui::ButtonVariant::Default,
    gp::Float32 width = 0.0f,
    gp::Float32 height = 0.0f
) noexcept;

/// @brief Draws an animated checkbox that replaces `ImGui::Checkbox()`: the box fills with the accent and the tick is
///        drawn stroke by stroke.
/// @param[in] label Label and ID (`"##id"` for a bare box).
/// @param[in,out] value Edited flag.
/// @return True on the frame @p value was toggled.
GP_IMGUI_API bool AnimatedCheckbox(const char* label, bool* value) noexcept;

/// @brief Draws an animated on/off switch (pill track, sliding thumb) for settings that apply immediately, as opposed
///        to checkboxes, which mark a choice that applies on confirmation.
/// @param[in] label Label and ID (`"##id"` for a bare switch).
/// @param[in,out] value Edited flag.
/// @return True on the frame @p value was toggled.
GP_IMGUI_API bool ToggleSwitch(const char* label, bool* value) noexcept;

/// @brief Draws a small solid rounded tag ("Active", "Sub-Object", "Vulkan"), vertically centered on a frame line.
/// @details The text color is chosen for contrast against @p color: near-black on bright tags, white on dark ones.
/// @param[in] text Tag text.
/// @param[in] color Tag fill color.
GP_IMGUI_API void StatusBadge(const char* text, const ImVec4& color) noexcept;

}   // namespace ImGui
