// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/color/PixelFormat.hpp"    // IWYU pragma: keep

namespace gp::cooker
{

/// @brief Encodes one mip from linear `Float32` RGBA texels to a stored pixel format.
/// @details sRGB textures are encoded from sRGB-transformed 8-bit values, because the GPU decodes them through an
///          sRGB view. Block formats pad partial edge blocks by repeating the last row and column.
/// @param[in] texels `width * height` linear RGBA texels.
/// @param[in] width Mip width.
/// @param[in] height Mip height.
/// @param[in] format Target format.
/// @param[in] isSRGB True when the texture is sampled through an sRGB view.
/// @param[out] outBytes Receives exactly `get2DTextureMipSizeInBytes` bytes for the mip.
/// @return False if the format is not supported by the cooker.
[[nodiscard]] bool encodeTexels(
    const Float32* const texels,
    const UInt32 width,
    const UInt32 height,
    const math::PixelFormat format,
    const bool isSRGB,
    gp::Vector<UInt8>& outBytes
) noexcept;

}   // namespace gp::cooker
