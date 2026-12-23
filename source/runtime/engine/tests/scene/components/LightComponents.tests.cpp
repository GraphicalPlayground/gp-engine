// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/components/LightComponents.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "scene/components/TransformComponents.hpp"
#include <gtest/gtest.h>

namespace gp::engine::tests
{

// Elevation and azimuth place the light where they say, and read back unchanged, even at the zenith.
TEST(LightComponentsTest, SkyAnglesRoundTrip)
{
    const SkyAngles cases[] = {
        {   0.0f,    0.0f },
        {  30.0f,   90.0f },
        { -45.0f, -120.0f },
        {  90.0f,   60.0f },
        { -90.0f,   60.0f },
        {  89.0f,  170.0f }
    };
    for (const SkyAngles& expected: cases)
    {
        LocalTransform local{};
        setSkyAngles(local, expected);
        const SkyAngles actual = getSkyAngles(local);
        EXPECT_NEAR(actual.elevation, expected.elevation, 0.05f);
        EXPECT_NEAR(actual.azimuth, expected.azimuth, 0.05f);
    }

    LocalTransform local{};
    setSkyAngles(local, SkyAngles{ 0.0f, 90.0f });
    const simd::Vector4F toLight =
        simd::quatMulVector3(simd::vectorSet(0.0f, 0.0f, 1.0f, 0.0f), local.transform.rotation);
    EXPECT_NEAR(simd::vectorGetX(toLight), 1.0f, 1.0e-4f);
}

// The angles agree with the look-at convention the scenes place their sun with.
TEST(LightComponentsTest, SkyAnglesMatchLookAt)
{
    const LocalTransform sun = makeLookAtTransform(
        math::Vector3<Float32>::zero(),
        math::Vector3<Float32>{ -1.0f, -1.0f, 0.0f },
        math::Vector3<Float32>{ 0.0f, 1.0f, 0.0f }
    );
    const SkyAngles angles = getSkyAngles(sun);
    EXPECT_NEAR(angles.elevation, 45.0f, 0.05f);
    EXPECT_NEAR(angles.azimuth, 90.0f, 0.05f);
}

}   // namespace gp::engine::tests
