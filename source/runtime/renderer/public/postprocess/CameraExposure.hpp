// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cmath>

namespace gp::renderer
{

/// @brief Contents of `ExposureBuffer`, written by `AutoExposure.hlsl` (four `Float32`).
struct ExposureData
{
    /// @brief Exposure value at ISO 100 the eye or the camera is set to.
    gp::Float32 adaptedEV100{ 0.0f };

    /// @brief Multiplier from scene radiance to display-referred color, exposure bias included.
    gp::Float32 exposureScale{ 1.0f };

    /// @brief Factor this frame's scene color already carries.
    gp::Float32 preExposure{ 1.0f };

    /// @brief `1 / preExposure`.
    gp::Float32 invPreExposure{ 1.0f };
};

static_assert(sizeof(ExposureData) == 16u, "ExposureData must match the four floats of AutoExposure.hlsl.");

/// @brief Exposure of a camera from its settings: `EV100 = log2(N^2 / t * 100 / S)`.
/// @param[in] apertureFStop Aperture `N` in f-stops (`> 0`).
/// @param[in] shutterSeconds Shutter time `t` in seconds (`> 0`).
/// @param[in] iso Sensor sensitivity `S` (`> 0`).
/// @return Exposure value at ISO 100.
[[nodiscard]] inline gp::Float32
    computeEV100(const gp::Float32 apertureFStop, const gp::Float32 shutterSeconds, const gp::Float32 iso) noexcept
{
    return std::log2(apertureFStop * apertureFStop / shutterSeconds * 100.0f / iso);
}

/// @brief Multiplier that maps the radiance saturating a sensor at `ev100` to `1` (`Lmax = 1.2 * 2^EV100`).
/// @note Twin of `exposureScaleFromEV100` in `AutoExposure.hlsl`.
/// @param[in] ev100 Exposure value at ISO 100.
/// @return Linear exposure multiplier.
[[nodiscard]] inline gp::Float32 computeExposureScale(const gp::Float32 ev100) noexcept
{
    return 1.0f / (1.2f * std::exp2(ev100));
}

}   // namespace gp::renderer
