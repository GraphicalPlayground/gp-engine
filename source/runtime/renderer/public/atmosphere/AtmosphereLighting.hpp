// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "atmosphere/AtmosphereTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Renderer.hpp"
#include "scene/GpuLight.hpp"

namespace gp::renderer
{

/// @brief Share of a distant light that reaches a height through the air, per color channel.
/// @details CPU twin of `sampleTransmittanceToLight` in `AtmosphereCommon.hlsli`, integrated instead of read from the
///          table: lights are uploaded before the graph runs, so their color at the camera is needed on the CPU. Falls
///          smoothly to zero while the light's disk sinks below the horizon.
/// @param[in] medium Medium and planet.
/// @param[in] heightKm Height above the ground, in kilometers.
/// @param[in] zenithCosine Cosine of the light's angle from the vertical.
/// @param[out] outTransmittance Receives the RGB transmittance in `[0, 1]`.
GP_RENDERER_API void computeTransmittanceToLight(
    const rendercore::AtmosphereMediumParams& medium,
    Float32 heightKm,
    Float32 zenithCosine,
    Float32 (&outTransmittance)[3]
) noexcept;

/// @brief Resolves the frame's atmosphere and the lights as they arrive under it.
/// @details The first two directional lights, the sun and the moon, sit outside the air: their colors are illuminances
///          above it, and `outLights` holds what is left of them at the camera. The brighter of the two comes first,
///          because the first directional light owns the shadow maps; so shadows pass from the sun to the moon at dusk,
///          when the sun has set and the swap cannot be seen. When both survive, the other follows it; once dark it is
///          dropped. Every other light is copied unchanged.
/// @param[in] medium Medium and planet.
/// @param[in] sceneLights Lights of the scene, as authored.
/// @param[in] cameraHeightMeters World-space camera height; the ground is at zero.
/// @param[out] outLights Receives the lights to shade with. Keeps its capacity across frames.
/// @return The atmosphere to render, enabled.
[[nodiscard]] GP_RENDERER_API rendercore::AtmosphereViewParams resolveAtmosphere(
    const rendercore::AtmosphereMediumParams& medium,
    gp::ConstVectorView<GpuLight> sceneLights,
    Float32 cameraHeightMeters,
    gp::Vector<GpuLight>& outLights
);

}   // namespace gp::renderer
