// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "ImGui.hpp"
#include "ImGuiForward.hpp"
#include "maths/color/ColorForward.hpp"

namespace gp::imgui
{

/// @brief Converts an 8-bit sRGB `Color` to the normalized `ImVec4` Dear ImGui draws with.
/// @details Dear ImGui does no color management: it writes floats straight into an 8-bit sRGB back buffer, so an
///          sRGB-encoded `Color` maps 1:1 by dividing each channel by 255.
/// @param[in] color Source color.
/// @return Normalized sRGB color in `[0, 1]`.
[[nodiscard]] GP_IMGUI_API ImVec4 toImVec4(const gp::math::Color& color) noexcept;

/// @brief Quantizes a normalized sRGB `ImVec4` back to an 8-bit `Color`.
/// @details Channels are clamped to `[0, 1]` and rounded to nearest, so `toColor(toImVec4(c)) == c` for every `c`.
/// @param[in] color Normalized sRGB color.
/// @return 8-bit color.
[[nodiscard]] GP_IMGUI_API gp::math::Color toColor(const ImVec4& color) noexcept;

/// @brief Reinterprets a `LinearColor` as an `ImVec4` without any transfer function (for editing raw values).
/// @param[in] color Linear color, HDR values preserved.
/// @return `(r, g, b, a)` copied verbatim.
[[nodiscard]] GP_IMGUI_API ImVec4 toImVec4(const gp::math::LinearColor& color) noexcept;

/// @brief Reinterprets an `ImVec4` as a `LinearColor` without any transfer function.
/// @param[in] color Raw linear values.
/// @return `(x, y, z, w)` copied verbatim.
[[nodiscard]] GP_IMGUI_API gp::math::LinearColor toLinearColor(const ImVec4& color) noexcept;

/// @brief Encodes a `LinearColor` for on-screen preview: sRGB OETF, clamped to `[0, 1]`.
/// @details Use this for swatches. Feeding linear values straight to Dear ImGui would display them too dark, since
///          the back buffer expects display-referred (gamma-encoded) values.
/// @param[in] color Linear color (HDR values saturate to white).
/// @return Normalized sRGB color.
[[nodiscard]] GP_IMGUI_API ImVec4 toDisplayImVec4(const gp::math::LinearColor& color) noexcept;

}   // namespace gp::imgui
