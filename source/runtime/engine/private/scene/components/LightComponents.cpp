// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/components/LightComponents.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include <cmath>

namespace gp::engine
{

namespace
{

/// @brief Degrees to radians.
constexpr Float32 kRadiansPerDegree = math::Constants<Float32>::pi / 180.0f;

/// @brief Horizontal length under which a unit direction counts as vertical.
constexpr Float32 kVerticalEpsilon = 1.0e-3f;

/// @brief Illuminance, in lux, under which a light authored without a range is dropped.
constexpr Float32 kLightCutoffLux = 0.01f;

}   // namespace

Float32 computeUnboundedLightRange(const Float32 intensity) noexcept
{
    return gp::math::max(std::sqrt(gp::math::max(intensity, 0.0f) / kLightCutoffLux), LightComponent{}.range);
}

SkyAngles getSkyAngles(const LocalTransform& local) noexcept
{
    const simd::Vector4F toLight =
        simd::quatMulVector3(simd::vectorSet(0.0f, 0.0f, 1.0f, 0.0f), local.transform.rotation);
    const Float32 x = simd::vectorGetX(toLight);
    const Float32 z = simd::vectorGetZ(toLight);
    const Float32 horizontal = std::sqrt(x * x + z * z);

    SkyAngles angles{};
    angles.elevation = std::atan2(simd::vectorGetY(toLight), horizontal) / kRadiansPerDegree;
    if (horizontal > kVerticalEpsilon)
    {
        angles.azimuth = std::atan2(x, z) / kRadiansPerDegree;
    }
    else
    {
        const simd::Vector4F right =
            simd::quatMulVector3(simd::vectorSet(1.0f, 0.0f, 0.0f, 0.0f), local.transform.rotation);
        angles.azimuth = std::atan2(-simd::vectorGetZ(right), simd::vectorGetX(right)) / kRadiansPerDegree;
    }
    return angles;
}

void setSkyAngles(LocalTransform& local, const SkyAngles& angles) noexcept
{
    const simd::QuatF pitch =
        simd::quatFromAxisAngle(simd::vectorSet(1.0f, 0.0f, 0.0f, 0.0f), -angles.elevation * kRadiansPerDegree);
    const simd::QuatF yaw =
        simd::quatFromAxisAngle(simd::vectorSet(0.0f, 1.0f, 0.0f, 0.0f), angles.azimuth * kRadiansPerDegree);
    local.transform.rotation = simd::quatMul(pitch, yaw);
}

}   // namespace gp::engine
