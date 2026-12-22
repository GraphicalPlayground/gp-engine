// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "atmosphere/AtmosphereTypes.hpp"
#include "../support/GoldenBytes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsAtmosphereTest, ViewParamsGoldenBytes)
{
    // Every value differs, so a moved or resized field shifts the whole image.
    AtmosphereViewParams view{};
    view.lights[0].direction[1] = 0.5f;
    view.lights[0].illuminance[2] = 7.0f;
    view.lights[1].illuminance[0] = 9.0f;
    view.cameraHeight = 2.0f;
    view.isEnabled = 1u;

    GoldenBytes golden{};
    golden.f32(0.005802f).f32(0.013558f).f32(0.0331f).f32(8.0f);
    golden.f32(0.003996f).f32(0.003996f).f32(0.003996f).f32(1.2f);
    golden.f32(0.0044f).f32(0.0044f).f32(0.0044f).f32(0.8f);
    golden.f32(0.00065f).f32(0.001881f).f32(0.000085f).f32(25.0f);
    golden.f32(0.3f).f32(0.3f).f32(0.3f).f32(15.0f);
    golden.f32(6360.0f).f32(100.0f).f32(0.0f).f32(0.0f);
    golden.f32(0.0f).f32(0.5f).f32(0.0f).f32(0.0f).f32(0.0f).f32(0.0f).f32(7.0f).f32(0.0f);
    golden.f32(0.0f).f32(1.0f).f32(0.0f).f32(0.0f).f32(9.0f).f32(0.0f).f32(0.0f).f32(0.0f);
    golden.f32(2.0f).u32(1u).f32(0.0f).f32(0.0f).expectMatches(view);
}

}   // namespace gp::rendercore::tests
