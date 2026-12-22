// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "atmosphere/AtmosphereLighting.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

/// @brief World units (meters) to kilometers.
constexpr Float32 kWorldToKm = 0.001f;

/// @brief Lowest camera height, in kilometers (`kAtmosphereMinHeight` in `AtmosphereCommon.hlsli`).
constexpr Float32 kMinHeightKm = 0.001f;

/// @brief Highest camera height, in kilometers: past it the planet is a few pixels wide.
constexpr Float32 kMaxHeightKm = 100000.0f;

/// @brief Angular radius of the sun and moon disks (`kSunAngularRadius` in `LightEvaluation.hlsli`).
constexpr Float32 kLightAngularRadius = 0.00465f;

/// @brief Integration steps of `computeTransmittanceToLight`.
constexpr UInt32 kTransmittanceSteps = 64u;

/// @brief Returns the brightest channel of a light.
/// @param[in] light Light to measure.
/// @return Maximum of its RGB color.
[[nodiscard]] Float32 getPeakColor(const GpuLight& light) noexcept
{
    return gp::math::max(light.color[0], light.color[1], light.color[2]);
}

}   // namespace

void computeTransmittanceToLight(
    const rendercore::AtmosphereMediumParams& medium,
    const Float32 heightKm,
    const Float32 zenithCosine,
    Float32 (&outTransmittance)[3]
) noexcept
{
    // Heights, not radii: see `AtmosphereCommon.hlsli` for the precision they keep.
    const Float32 height = gp::math::max(heightKm, 0.0f);
    const Float32 radius = medium.bottomRadius + height;
    const Float32 groundGap = height * (2.0f * medium.bottomRadius + height);
    const Float32 horizonCosine = -std::sqrt(groundGap) / radius;
    const Float32 halfWidth = medium.bottomRadius / radius * kLightAngularRadius;
    const Float32 x = gp::math::clamp((zenithCosine - horizonCosine + halfWidth) / (2.0f * halfWidth), 0.0f, 1.0f);
    const Float32 visible = x * x * (3.0f - 2.0f * x);

    const Float32 b = radius * gp::math::max(zenithCosine, horizonCosine);
    const Float32 topGap =
        (height - medium.atmosphereHeight) * (2.0f * medium.bottomRadius + height + medium.atmosphereHeight);
    // Above the air, rays that miss it have no positive exit.
    const Float32 discriminant = b * b - topGap;
    const Float32 end = (discriminant > 0.0f) ? gp::math::max(-b + std::sqrt(discriminant), 0.0f) : 0.0f;

    Float32 opticalDepth[3]{};
    Float32 previous = 0.0f;
    for (UInt32 i = 0u; i < kTransmittanceSteps; ++i)
    {
        const Float32 fraction = static_cast<Float32>(i + 1u) / static_cast<Float32>(kTransmittanceSteps);
        const Float32 next = end * fraction * fraction;
        const Float32 t = 0.5f * (previous + next);
        const Float32 stepLength = next - previous;
        previous = next;

        const Float32 gap = t * (t + 2.0f * b) + groundGap;
        const Float32 h = gp::math::max(
            gap /
                (std::sqrt(gp::math::max(gap + medium.bottomRadius * medium.bottomRadius, 0.0f)) + medium.bottomRadius),
            0.0f
        );
        if (h > medium.atmosphereHeight)
        {
            continue;
        }
        const Float32 rayleighDensity = std::exp(-h / medium.rayleighScaleHeight);
        const Float32 mieDensity = std::exp(-h / medium.mieScaleHeight);
        const Float32 ozoneDensity =
            gp::math::max(1.0f - gp::math::abs(h - medium.ozoneCenter) / medium.ozoneHalfWidth, 0.0f);
        for (UInt32 c = 0u; c < 3u; ++c)
        {
            opticalDepth[c] += stepLength * (medium.rayleighScattering[c] * rayleighDensity +
                                             (medium.mieScattering[c] + medium.mieAbsorption[c]) * mieDensity +
                                             medium.ozoneAbsorption[c] * ozoneDensity);
        }
    }
    for (UInt32 c = 0u; c < 3u; ++c)
    {
        outTransmittance[c] = std::exp(-opticalDepth[c]) * visible;
    }
}

rendercore::AtmosphereViewParams resolveAtmosphere(
    const rendercore::AtmosphereMediumParams& medium,
    const gp::ConstVectorView<GpuLight> sceneLights,
    const Float32 cameraHeightMeters,
    gp::Vector<GpuLight>& outLights
)
{
    rendercore::AtmosphereViewParams view{};
    view.medium = medium;
    view.isEnabled = 1u;
    view.cameraHeight = gp::math::clamp(cameraHeightMeters * kWorldToKm, kMinHeightKm, kMaxHeightKm);

    outLights.clear();
    GpuLight arriving[rendercore::kAtmosphereLightCount]{};
    UInt32 count = 0u;
    for (const GpuLight& light: sceneLights)
    {
        if (light.type != GpuLightType::Directional || count == rendercore::kAtmosphereLightCount)
        {
            continue;
        }
        rendercore::AtmosphereViewParams::Light& outside = view.lights[count];
        GpuLight& inside = arriving[count];
        inside = light;
        Float32 transmittance[3]{};
        computeTransmittanceToLight(medium, view.cameraHeight, -light.direction[1], transmittance);
        for (UInt32 c = 0u; c < 3u; ++c)
        {
            outside.direction[c] = -light.direction[c];
            outside.illuminance[c] = light.color[c];
            inside.color[c] = light.color[c] * transmittance[c];
        }
        ++count;
    }

    if (count > 0u)
    {
        const UInt32 main = (count == 2u && getPeakColor(arriving[1]) > getPeakColor(arriving[0])) ? 1u : 0u;
        // The main light stays even when dark: the shadow maps follow its direction.
        outLights.pushBack(arriving[main]);
        if (count == 2u && getPeakColor(arriving[1u - main]) > 0.0f)
        {
            outLights.pushBack(arriving[1u - main]);
        }
    }
    UInt32 directionalIndex = 0u;
    for (const GpuLight& light: sceneLights)
    {
        if (light.type != GpuLightType::Directional || directionalIndex++ >= rendercore::kAtmosphereLightCount)
        {
            outLights.pushBack(light);
        }
    }
    return view;
}

}   // namespace gp::renderer
