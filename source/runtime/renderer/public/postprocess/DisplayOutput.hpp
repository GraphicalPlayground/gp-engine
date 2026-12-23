// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::renderer
{

/// @brief How the output stage encodes light for the target it writes.
/// @note Mirrors `kEncode*` in `Tonemap.hlsl`.
enum class DisplayEncoding : gp::UInt32
{
    Linear = 0u,   ///< Paper white is 1; the target itself applies the sRGB curve on store.
    Srgb = 1u,     ///< Standard range, sRGB curve.
    Pq = 2u,       ///< High dynamic range, BT.2020 primaries and SMPTE ST 2084 curve (`R10G10B10A2_UNorm`).
    ScRgb = 3u     ///< High dynamic range, linear Rec. 709 with 1 at 80 nits (`R16G16B16A16_Float`).
};

/// @brief Checks whether an encoding can carry light brighter than paper white.
/// @param[in] encoding Encoding to check.
/// @return True for the high dynamic range encodings.
[[nodiscard]] constexpr bool isHighDynamicRange(const DisplayEncoding encoding) noexcept
{
    return encoding == DisplayEncoding::Pq || encoding == DisplayEncoding::ScRgb;
}

}   // namespace gp::renderer
