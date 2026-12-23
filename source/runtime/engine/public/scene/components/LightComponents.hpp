// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "CoreMinimal.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/GpuLight.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::engine
{

/// @brief Illuminance of the sun above the atmosphere, in lux; clear air lets about 100000 of them reach the ground.
inline constexpr Float32 kSunIlluminanceLux = 128000.0f;

/// @brief Illuminance of the full moon above the atmosphere, in lux.
inline constexpr Float32 kFullMoonIlluminanceLux = 0.32f;

/// @brief Range of a light authored without one: where it has faded to 0.01 lux, a tenth of a moonlit night.
/// @param[in] intensity Luminous intensity in candela.
/// @return Range in meters, at least the default of `LightComponent`.
[[nodiscard]] GP_ENGINE_API Float32 computeUnboundedLightRange(Float32 intensity) noexcept;

/// @brief A light placed by its `WorldTransform`: position from the translation, direction along local -Z.
/// @details Physical units: `intensity` is candela for point and spot lights (irradiance falls off as `1 / d^2`) and
///          lux for directional lights (irradiance arrives unchanged). Shaders use it as-is, no conversion.
struct LightComponent
{
    renderer::GpuLightType type{ renderer::GpuLightType::Point };   //<! Shape.
    Float32 color[3]{ 1.0f, 1.0f, 1.0f };                           //<! Linear RGB color.
    Float32 intensity{ 1.0f };                                      //<! Candela (point/spot) or lux (directional).
    Float32 range{ 10.0f };                                         //<! Point/spot falloff distance.
    Float32 spotCosInner{ 1.0f };                                   //<! Spot: cosine of the fully lit half-angle.
    Float32 spotCosOuter{ 0.0f };                                   //<! Spot: cosine of the unlit half-angle.
};

GP_ECS_COMPONENT(LightComponent);

/// @brief Where a directional light stands in the sky, in degrees.
struct SkyAngles
{
    Float32 elevation{ 0.0f };   //<! Height above the horizon: -90 (nadir) to 90 (zenith).
    Float32 azimuth{ 0.0f };     //<! Heading around +Y: 0 is +Z, 90 is +X; -180 to 180.
};

/// @brief Measures where a directional light stands in the sky.
/// @note Straight up or down, the azimuth comes from the local X axis, so it survives the poles.
/// @param[in] local Transform of the light, whose -Z axis is where its light travels.
/// @return Elevation and azimuth of the light, relative to its parent.
[[nodiscard]] GP_ENGINE_API SkyAngles getSkyAngles(const LocalTransform& local) noexcept;

/// @brief Rotates a directional light to a place in the sky, without roll; position and scale are kept.
/// @param[in,out] local Transform of the light.
/// @param[in] angles Elevation and azimuth, relative to its parent.
GP_ENGINE_API void setSkyAngles(LocalTransform& local, const SkyAngles& angles) noexcept;

/// @brief The `RenderScene` light created for an entity; added by `RenderSyncSystem`, never by gameplay code.
struct RenderLightLink
{
    renderer::LightHandle handle{};   //<! Light in the render scene.
};

GP_ECS_COMPONENT(RenderLightLink);

}   // namespace gp::engine
