// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiColorConversion.hpp"
#include "imgui.h"
#include "maths/color/Color.hpp"
#include "maths/color/LinearColor.hpp"

namespace gp::imgui
{

namespace
{

/// @brief Clamps a normalized channel to `[0, 1]` and rounds it to the nearest 8-bit code.
/// @param[in] value Normalized channel (NaN maps to 0).
/// @return 8-bit channel.
[[nodiscard]] gp::UInt8 quantizeChannel(const gp::Float32 value) noexcept
{
    // Written as `!(value > 0)` so NaN takes the zero branch.
    if (!(value > 0.0f))
    {
        return 0u;
    }
    if (value >= 1.0f)
    {
        return 255u;
    }
    return static_cast<gp::UInt8>(value * 255.0f + 0.5f);
}

}   // namespace

ImVec4 toImVec4(const gp::math::Color& color) noexcept
{
    constexpr gp::Float32 kInv255 = 1.0f / 255.0f;
    return ImVec4(
        static_cast<gp::Float32>(color.r) * kInv255,
        static_cast<gp::Float32>(color.g) * kInv255,
        static_cast<gp::Float32>(color.b) * kInv255,
        static_cast<gp::Float32>(color.a) * kInv255
    );
}

gp::math::Color toColor(const ImVec4& color) noexcept
{
    return gp::math::Color(
        quantizeChannel(color.x), quantizeChannel(color.y), quantizeChannel(color.z), quantizeChannel(color.w)
    );
}

ImVec4 toImVec4(const gp::math::LinearColor& color) noexcept
{
    return ImVec4(color.r, color.g, color.b, color.a);
}

gp::math::LinearColor toLinearColor(const ImVec4& color) noexcept
{
    return gp::math::LinearColor(color.x, color.y, color.z, color.w);
}

ImVec4 toDisplayImVec4(const gp::math::LinearColor& color) noexcept
{
    return toImVec4(color.toColorSRGB());
}

}   // namespace gp::imgui
