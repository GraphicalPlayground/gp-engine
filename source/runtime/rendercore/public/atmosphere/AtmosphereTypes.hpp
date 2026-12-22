// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Lights that scatter in the atmosphere: the sun and the moon.
inline constexpr UInt32 kAtmosphereLightCount = 2u;

/// @brief Medium and planet of the atmosphere (96 bytes): lengths in kilometers, coefficients per kilometer.
/// @details Defaults describe the Earth at sea level: air molecules (Rayleigh), aerosols (Mie) and the ozone layer.
///          Mirrors `AtmosphereMediumParams` in `/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli`.
struct AtmosphereMediumParams
{
public:
    Float32 rayleighScattering[3]{ 0.005802f, 0.013558f, 0.0331f };   ///< Air scattering at sea level.
    Float32 rayleighScaleHeight{ 8.0f };                              ///< Height at which air thins by `e`.
    Float32 mieScattering[3]{ 0.003996f, 0.003996f, 0.003996f };      ///< Aerosol scattering at sea level.
    Float32 mieScaleHeight{ 1.2f };                                   ///< Height at which aerosols thin by `e`.
    Float32 mieAbsorption[3]{ 0.0044f, 0.0044f, 0.0044f };            ///< Aerosol absorption at sea level.
    Float32 miePhaseG{ 0.8f };                                        ///< Forward bias of aerosol scattering.
    Float32 ozoneAbsorption[3]{ 0.00065f, 0.001881f, 0.000085f };     ///< Ozone absorption at `ozoneCenter`.
    Float32 ozoneCenter{ 25.0f };                                     ///< Height of the densest ozone.
    Float32 groundAlbedo[3]{ 0.3f, 0.3f, 0.3f };                      ///< Diffuse reflectance of the planet.
    Float32 ozoneHalfWidth{ 15.0f };                                  ///< Ozone falls linearly to zero over this.
    Float32 bottomRadius{ 6360.0f };                                  ///< Planet radius.
    Float32 atmosphereHeight{ 100.0f };                               ///< Air ends at this height.
    Float32 pad[2]{ 0.0f, 0.0f };                                     ///< Pads the block to 16 bytes.
};

/// @brief One frame's atmosphere: the medium, the two lights outside it and the camera height (176 bytes).
/// @details Illuminances are those above the atmosphere (lux). The planet's top sits under the camera, at world
///          `y = 0`, with `+Y` up everywhere: the surface curves away, but the world axes never tilt.
///          Mirrors `AtmosphereViewParams` in `/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli`.
struct AtmosphereViewParams
{
public:
    /// @brief A light outside the atmosphere.
    struct Light
    {
    public:
        Float32 direction[3]{ 0.0f, 1.0f, 0.0f };     ///< Unit direction toward the light.
        Float32 pad0{ 0.0f };                         ///< Pads `direction`.
        Float32 illuminance[3]{ 0.0f, 0.0f, 0.0f };   ///< Linear RGB illuminance above the atmosphere.
        Float32 pad1{ 0.0f };                         ///< Pads `illuminance`.
    };

    AtmosphereMediumParams medium{};         ///< Medium and planet.
    Light lights[kAtmosphereLightCount]{};   ///< Sun and moon, in either order.
    Float32 cameraHeight{ 0.001f };          ///< Camera height above the ground, in kilometers (at least 1 m).
    UInt32 isEnabled{ 0u };                  ///< 1: this atmosphere; 0: the procedural sky.
    Float32 pad[2]{ 0.0f, 0.0f };            ///< Pads the block to 16 bytes.
};

static_assert(sizeof(AtmosphereMediumParams) == 96u, "AtmosphereMediumParams must match AtmosphereCommon.hlsli.");
static_assert(offsetof(AtmosphereMediumParams, groundAlbedo) == 64u);
static_assert(offsetof(AtmosphereMediumParams, bottomRadius) == 80u);
static_assert(sizeof(AtmosphereViewParams) == 176u, "AtmosphereViewParams must match AtmosphereCommon.hlsli.");
static_assert(offsetof(AtmosphereViewParams, lights) == 96u);
static_assert(offsetof(AtmosphereViewParams, cameraHeight) == 160u);
static_assert(std::is_trivially_copyable_v<AtmosphereViewParams>);

}   // namespace gp::rendercore
