// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"
#include "ImGuiForward.hpp"
#include "style/ImGuiTheme.hpp"

namespace gp::imgui
{

/// @brief Typographic roles of the editor design system.
/// @details Widgets ask for a role, never for a font: the mapping to a typeface and weight lives in one place
///          (`addThemeFont()`), so re-skinning the typography is a one-file change.
enum class FontRole : gp::UInt8
{
    /// @brief Body text and values (Mona Sans Regular).
    Body = 0,

    /// @brief Control labels and emphasis (Mona Sans Medium).
    Label,

    /// @brief Section bars, panel headings, badges (Mona Sans SemiBold).
    Heading,

    /// @brief Numbers, code, console (Mona Sans Mono Regular): fixed advance keeps columns of digits aligned.
    Mono
};

/// @brief Motion tokens: how long each class of interaction takes, in seconds.
/// @details Editors are dense and driven by repetition, so motion exists to confirm an action, never to decorate it.
///          Everything is short, interruptible and ends before the user's next input: feedback (press, hover) sits
///          around the 100 ms perceptual threshold, state changes (toggle, focus) at 150 ms, structure changes
///          (expand) at 180 ms. The values follow common design-system practice (see `docs/DesignSystem.md`).
namespace motion
{

/// @brief Press feedback.
inline constexpr gp::Float32 kPress = 0.08f;

/// @brief Hover fade in and out.
inline constexpr gp::Float32 kHover = 0.12f;

/// @brief Toggle thumb slide and checkmark draw-in.
inline constexpr gp::Float32 kToggle = 0.15f;

/// @brief Focus ring fade.
inline constexpr gp::Float32 kFocus = 0.14f;

/// @brief Chevron rotation and other structural transitions.
inline constexpr gp::Float32 kExpand = 0.18f;

}   // namespace motion

/// @brief Registers the engine fonts of @p theme in @p atlas and remembers them for `getThemeFont()`.
/// @note Single global registry: Dear ImGui itself is single-context here (one `ImGuiLayer`).
/// @param[in] theme Theme whose typeface set to load. `Modern` loads Mona Sans (Regular, Medium, SemiBold) and Mona
///            Sans Mono; every other theme maps all roles onto Dear ImGui's default font.
/// @param[in,out] atlas Font atlas receiving the fonts; call before the first frame.
/// @return The body font (also the atlas default), or `nullptr` on failure.
GP_IMGUI_API ImFont* addThemeFont(const ImGuiTheme theme, ImFontAtlas& atlas) noexcept;

/// @brief Forgets the fonts registered by `addThemeFont()`.
/// @details Fonts die with their atlas, so the registry must be cleared before the ImGui context is destroyed;
///          otherwise `getThemeFont()` would hand out dangling pointers to the next context. `ImGuiLayer::shutdown()`
///          does this automatically.
GP_IMGUI_API void clearThemeFonts() noexcept;

/// @brief Resolves a typographic role to a font.
/// @param[in] role Role to resolve.
/// @return The role's font, or the current font while no theme fonts are registered. Never `nullptr` inside a frame.
[[nodiscard]] GP_IMGUI_API ImFont* getThemeFont(const FontRole role) noexcept;

/// @brief Pushes @p role at the style's base size. Pair with `popThemeFont()`.
/// @details Every role shares one size on purpose: ImGui derives frame height from the font size, so a smaller mono
///          face would make value boxes shorter than their neighbors.
/// @param[in] role Role to push.
GP_IMGUI_API void pushThemeFont(const FontRole role) noexcept;

/// @brief Pops the font pushed by `pushThemeFont()`.
GP_IMGUI_API void popThemeFont() noexcept;

/// @brief Enables or disables all design-system animation (accessibility: "reduce motion").
/// @details With motion disabled `animateTowards()` snaps, so every widget still reflects its state, just instantly.
/// @param[in] isEnabled False to snap every animation.
GP_IMGUI_API void setMotionEnabled(const bool isEnabled) noexcept;

/// @brief Checks whether animation is enabled.
/// @return True unless `setMotionEnabled(false)` was called.
[[nodiscard]] GP_IMGUI_API bool isMotionEnabled() noexcept;

/// @brief Moves a per-widget scalar toward @p target, frame-rate independent and interruptible.
/// @details Exponential smoothing: `value += (target - value) * (1 - exp(-dt / tau))`, with `tau = duration / 3`, so
///          the value covers about 95 % of the distance in @p durationSeconds. Compared with fixed tweens it needs no
///          start time and no easing state (one float per widget in the window's `ImGuiStorage`), and retargeting
///          mid-flight (mouse leaves while the hover is still fading in) continues smoothly from the current value
///          instead of jumping, which is what keeps dense, fast-clicked editor UIs from feeling laggy.
///          The first call for an ID returns @p target directly: widgets appear in their final state, never animate in.
/// @note Call once per widget per frame, inside the widget's ID scope.
/// @param[in] id Widget-unique ID within the current window.
/// @param[in] target Value to approach (usually 0 or 1).
/// @param[in] durationSeconds Time to cover ~95 % of the distance; see `motion`.
/// @return The new current value.
GP_IMGUI_API gp::Float32
    animateTowards(const ImGuiID id, const gp::Float32 target, const gp::Float32 durationSeconds) noexcept;

}   // namespace gp::imgui
