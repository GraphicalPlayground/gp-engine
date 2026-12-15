// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Two-band (SH2, L1) and three-band (SH3, L2) real Spherical Harmonics basis mirroring
// `source/runtime/core/public/maths/sh/SphericalHarmonics.hpp`.
//
// Mounted at `/Engine/RenderCore`; include as `#include "/Engine/RenderCore/math/SphericalHarmonics.hlsli"`.

#pragma once

#include "/Engine/RenderCore/math/MathConstants.hlsli"

static const float kShY00 = 0.28209479f;
static const float kShY1 = 0.48860251f;
static const float kShY2m2 = 1.09254843f;
static const float kShY20 = 0.31539157f;
static const float kShY22 = 0.54627422f;

static const float kShCosineL0 = 3.14159265f;
static const float kShCosineL1 = 2.09439510f;
static const float kShCosineL2 = 0.78539816f;

/// @brief Evaluates the 4 real SH2 (L0 + L1) basis functions for unit direction `dir`.
float4 sh2EvaluateBasis(float3 dir)
{
    return float4(kShY00, -kShY1 * dir.y, kShY1 * dir.z, -kShY1 * dir.x);
}

/// @brief Projects a directional scalar `value` along unit `dir` into SH2.
float4 sh2ProjectDirection(float3 dir, float value)
{
    return sh2EvaluateBasis(dir) * value;
}

/// @brief Convolves an SH2 radiance band with the clamped Lambertian cosine lobe.
float4 sh2ConvolveCosineLobe(float4 sh)
{
    return float4(sh.x * kShCosineL0, sh.yzw * kShCosineL1);
}

/// @brief Evaluates cosine-convolved Lambertian irradiance from an SH2 radiance vector along `normal`.
float sh2EvaluateIrradiance(float4 sh, float3 normal)
{
    return max(dot(sh2ConvolveCosineLobe(sh), sh2EvaluateBasis(normal)), 0.0f);
}

/// @brief Three-band (L0 + L1 + L2) real Spherical Harmonics coefficients.
struct SH3
{
    float4 band01;   ///< L0 + L1 (c[0..3]).
    float4 band2a;   ///< L2 (c[4..7]).
    float band2b;    ///< L2 (c[8]).
};

/// @brief Evaluates the 9 real SH3 basis functions for unit direction `dir`.
SH3 sh3EvaluateBasis(float3 dir)
{
    SH3 res;
    res.band01 = sh2EvaluateBasis(dir);
    res.band2a = float4(
        kShY2m2 * dir.x * dir.y,
        -kShY2m2 * dir.y * dir.z,
        kShY20 * (3.0f * dir.z * dir.z - 1.0f),
        -kShY2m2 * dir.x * dir.z
    );
    res.band2b = kShY22 * (dir.x * dir.x - dir.y * dir.y);
    return res;
}

/// @brief Convolves an SH3 radiance distribution with the clamped Lambertian cosine lobe.
SH3 sh3ConvolveCosineLobe(SH3 sh)
{
    SH3 res;
    res.band01 = sh2ConvolveCosineLobe(sh.band01);
    res.band2a = sh.band2a * kShCosineL2;
    res.band2b = sh.band2b * kShCosineL2;
    return res;
}

/// @brief Evaluates cosine-convolved Lambertian irradiance from an SH3 radiance distribution along `normal`.
float sh3EvaluateIrradiance(SH3 sh, float3 normal)
{
    const SH3 conv = sh3ConvolveCosineLobe(sh);
    const SH3 basis = sh3EvaluateBasis(normal);
    return max(dot(conv.band01, basis.band01) + dot(conv.band2a, basis.band2a) + conv.band2b * basis.band2b, 0.0f);
}
