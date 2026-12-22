// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "atmosphere/AtmosphereLighting.hpp"
#include "atmosphere/SkyCaptureSchedule.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Makes a directional light at an elevation, in degrees.
[[nodiscard]] GpuLight makeLight(const gp::Float32 elevation, const gp::Float32 illuminance) noexcept
{
    GpuLight light{};
    light.type = GpuLightType::Directional;
    light.direction[0] = -std::cos(elevation * 0.0174532925f);
    light.direction[1] = -std::sin(elevation * 0.0174532925f);
    light.direction[2] = 0.0f;
    light.color[0] = light.color[1] = light.color[2] = illuminance;
    return light;
}

}   // namespace

/// @brief The zenith transmittance equals the closed form; low light is dimmer and redder; a set light is black.
TEST(AtmosphereLightingTest, TransmittanceFollowsTheAir)
{
    const rendercore::AtmosphereMediumParams medium{};
    gp::Float32 zenith[3]{};
    computeTransmittanceToLight(medium, 0.0f, 1.0f, zenith);
    for (gp::UInt32 c = 0u; c < 3u; ++c)
    {
        // Straight up, the optical depth of an exponential layer is its density at the ground times its scale height.
        const gp::Float32 depth = medium.rayleighScattering[c] * medium.rayleighScaleHeight +
                                  (medium.mieScattering[c] + medium.mieAbsorption[c]) * medium.mieScaleHeight +
                                  medium.ozoneAbsorption[c] * medium.ozoneHalfWidth;
        EXPECT_NEAR(zenith[c], std::exp(-depth), 0.002f);
    }
    gp::Float32 low[3]{};
    computeTransmittanceToLight(medium, 0.0f, std::sin(0.05f), low);
    EXPECT_LT(low[0], zenith[0]);
    EXPECT_LT(low[2] / low[0], 0.2f * zenith[2] / zenith[0]);
    gp::Float32 set[3]{};
    computeTransmittanceToLight(medium, 0.0f, -0.02f, set);
    EXPECT_FLOAT_EQ(set[0], 0.0f);
    gp::Float32 space[3]{};
    computeTransmittanceToLight(medium, 500.0f, 0.5f, space);
    EXPECT_FLOAT_EQ(space[2], 1.0f);
}

/// @brief By day the sun comes first and the set moon is gone; by night the moon owns the first slot, and the shadows.
TEST(AtmosphereLightingTest, BrighterLightOwnsTheFirstSlot)
{
    GpuLight lamp{};
    lamp.color[0] = 7.0f;
    gp::Vector<GpuLight> lights{};
    const GpuLight day[] = { lamp, makeLight(40.0f, 2.0f), makeLight(-40.0f, 0.02f), makeLight(10.0f, 5.0f) };
    const rendercore::AtmosphereViewParams view =
        resolveAtmosphere({}, gp::ConstVectorView<GpuLight>(day, 4u), 1.7f, lights);
    ASSERT_EQ(lights.size(), 3u);
    EXPECT_FLOAT_EQ(lights[0].direction[1], day[1].direction[1]);
    EXPECT_LT(lights[0].color[2], 2.0f);
    EXPECT_FLOAT_EQ(lights[1].color[0], 7.0f) << "Other lights are copied unchanged.";
    EXPECT_FLOAT_EQ(lights[2].color[0], 5.0f) << "So is a third directional light.";
    EXPECT_FLOAT_EQ(view.lights[1].illuminance[0], 0.02f) << "The sky keeps the light above the air.";
    EXPECT_FLOAT_EQ(view.cameraHeight, 0.0017f);

    const GpuLight night[] = { makeLight(-40.0f, 2.0f), makeLight(40.0f, 0.02f) };
    static_cast<void>(resolveAtmosphere({}, gp::ConstVectorView<GpuLight>(night, 2u), -50.0f, lights));
    ASSERT_EQ(lights.size(), 1u);
    EXPECT_FLOAT_EQ(lights[0].direction[1], night[1].direction[1]);

    static_cast<void>(resolveAtmosphere({}, gp::ConstVectorView<GpuLight>(&lamp, 1u), 0.0f, lights));
    ASSERT_EQ(lights.size(), 1u) << "No sun: only the lamp.";
}

/// @brief One quadrant per frame, the lit atlas never the one being written, and no work once the sky stands still.
TEST(SkyCaptureScheduleTest, SpreadsAChangingSkyAndRestsOnAStillOne)
{
    SkyCaptureSchedule schedule{};
    SkyCaptureInputs sky{};
    sky.atmosphere.isEnabled = 1u;
    sky.atmosphere.lights[0].illuminance[0] = 2.0f;
    SkyCaptureStep step = schedule.advance(sky);
    EXPECT_EQ(step.quadrantCount, kSkyCaptureQuadrantCount) << "The first sky is captured whole.";
    EXPECT_EQ(step.readIndex, step.writeIndex);
    EXPECT_EQ(schedule.advance(sky).quadrantCount, 0u);

    const gp::UInt32 lit = step.readIndex;
    sky.atmosphere.lights[0].illuminance[0] = 2.01f;
    for (gp::UInt32 i = 0u; i < kSkyCaptureQuadrantCount; ++i)
    {
        step = schedule.advance(sky);
        EXPECT_EQ(step.firstQuadrant, i);
        EXPECT_EQ(step.quadrantCount, 1u);
        EXPECT_NE(step.writeIndex, lit);
        EXPECT_EQ(step.readIndex, (i + 1u == kSkyCaptureQuadrantCount) ? step.writeIndex : lit);
    }
    EXPECT_EQ(schedule.advance(sky).quadrantCount, 0u);

    sky.atmosphere.lights[0].direction[0] = 1.0f;
    sky.atmosphere.lights[0].direction[1] = 0.0f;
    EXPECT_EQ(schedule.advance(sky).quadrantCount, kSkyCaptureQuadrantCount) << "A jump is captured whole.";
}

}   // namespace gp::renderer::tests
