// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/sh/SphericalHarmonics.hpp"
#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::math::tests
{

TEST(SphericalHarmonicsTest, ProjectingConstantFunctionYieldsPureDc)
{
    // Uniform spherical quadrature over a dense Fibonacci sphere.
    constexpr UInt32 kSamples = 4096u;
    constexpr Float32 kConstantValue = 2.5f;
    const Float32 dOmega = (4.0f * sh::kPi) / static_cast<Float32>(kSamples);
    const Float32 goldenRatio = 1.6180339887498948482f;

    SH2 accum2{};
    SH3 accum3{};

    for (UInt32 i = 0u; i < kSamples; ++i)
    {
        const Float32 t = (static_cast<Float32>(i) + 0.5f) / static_cast<Float32>(kSamples);
        const Float32 cosTheta = 1.0f - 2.0f * t;
        const Float32 sinTheta = std::sqrt(1.0f - cosTheta * cosTheta);
        const Float32 phi = (2.0f * sh::kPi * static_cast<Float32>(i)) / goldenRatio;
        const Vector3F dir(sinTheta * std::cos(phi), cosTheta, sinTheta * std::sin(phi));

        accum2 += SH2::projectDirection(dir, kConstantValue) * dOmega;
        accum3 += SH3::projectDirection(dir, kConstantValue) * dOmega;
    }

    // Analytic DC coefficient for constant c is c * 2 * sqrt(pi).
    const Float32 expectedDc = kConstantValue * 2.0f * std::sqrt(sh::kPi);
    EXPECT_NEAR(accum2.c[0], expectedDc, 1e-2f);
    EXPECT_NEAR(accum3.c[0], expectedDc, 1e-2f);

    for (UInt32 i = 1u; i < 4u; ++i)
    {
        EXPECT_NEAR(accum2.c[i], 0.0f, 1e-2f);
    }
    for (UInt32 i = 1u; i < 9u; ++i)
    {
        EXPECT_NEAR(accum3.c[i], 0.0f, 1e-2f);
    }
}

TEST(SphericalHarmonicsTest, CosineLobeConvolutionMatchesAnalyticHemisphereIntegral)
{
    // Constant unit radiance L = 1 over the sphere has analytic Lambertian irradiance E = pi in every direction.
    SH2 unitSh2{};
    unitSh2.c[0] = 2.0f * std::sqrt(sh::kPi);
    SH3 unitSh3{};
    unitSh3.c[0] = 2.0f * std::sqrt(sh::kPi);

    const Vector3F testNormals[3] = {
        Vector3F(0.0f, 1.0f, 0.0f),
        Vector3F(1.0f, 0.0f, 0.0f),
        Vector3F(0.57735027f, 0.57735027f, 0.57735027f),
    };

    for (const Vector3F& n: testNormals)
    {
        EXPECT_NEAR(unitSh2.evaluateIrradiance(n), sh::kPi, 1e-4f);
        EXPECT_NEAR(unitSh3.evaluateIrradiance(n), sh::kPi, 1e-4f);
    }
}

}   // namespace gp::math::tests
