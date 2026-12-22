// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Thin-film interference (soap bubbles, oil slicks, anodized metal): a dielectric film of thickness `d` and index
// `eta2` sits on the base surface. Light reflected by the film's top and bottom interfaces interferes, so the
// reflectance depends on wavelength. Belcour & Barla (2017) integrate that interference against the CIE color matching
// functions in closed form (a Gaussian fit in Fourier space), which gives an RGB reflectance in a few ALU.
//
// The layered BSDF evaluates the film once, at the view angle, and uses the result as the specular `f0` of the slab
// below: Schlick's curve through that `f0` then drives both the lobe and the energy LUT, so the stack still integrates
// to exactly one in a white furnace (the film moves energy between colors, it never creates or loses it).
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/material/ThinFilm.hlsli"`.

#pragma once

#include "/Engine/RenderCore/math/MathConstants.hlsli"

// Below this thickness (nm) the film fades into the bare interface, so a zero-thickness film is no film.
static const float kThinFilmFadeThickness = 30.0f;

/// Schlick reflectance at normal incidence of the interface between indices `ior` and `incidentIor`.
float3 thinFilmIorToF0(float3 ior, float incidentIor)
{
    const float3 ratio = (ior - incidentIor) / (ior + incidentIor);
    return ratio * ratio;
}

/// Index of refraction (against air) whose normal-incidence reflectance is `f0`.
float3 thinFilmF0ToIor(float3 f0)
{
    const float3 root = sqrt(clamp(f0, 0.0f, 0.9999f));
    return (1.0f + root) / (1.0f - root);
}

/// Schlick's curve for a per-channel `f0`.
float3 thinFilmSchlick(float3 f0, float cosTheta)
{
    return f0 + (1.0f - f0) * pow(1.0f - saturate(cosTheta), 5.0f);
}

/// Linear-sRGB response of a phase difference: the Fourier transform of the color matching functions, fitted by
/// Gaussians (Belcour & Barla 2017, supplemental), evaluated at the optical path difference `opd` (nm).
float3 evaluateThinFilmSensitivity(float opd, float3 shift)
{
    const float phase = 2.0f * kPi * opd * 1.0e-9f;
    const float3 amplitude = float3(5.4856e-13f, 4.4201e-13f, 5.2481e-13f);
    const float3 position = float3(1.6810e+06f, 1.7953e+06f, 2.2084e+06f);
    const float3 variance = float3(4.3278e+09f, 9.3046e+09f, 6.6121e+09f);
    float3 xyz = amplitude * sqrt(2.0f * kPi * variance) * cos(position * phase + shift) *
                 exp(-phase * phase * variance);
    xyz.x += 9.7470e-14f * sqrt(2.0f * kPi * 4.5282e+09f) * cos(2.2399e+06f * phase + shift.x) *
             exp(-4.5282e+09f * phase * phase);
    xyz /= 1.0685e-7f;
    return float3(
        3.2404542f * xyz.x - 1.5371385f * xyz.y - 0.4985314f * xyz.z,
        -0.9692660f * xyz.x + 1.8760108f * xyz.y + 0.0415560f * xyz.z,
        0.0556434f * xyz.x - 0.2040259f * xyz.y + 1.0572252f * xyz.z
    );
}

/// RGB reflectance of a thin film of `thickness` nm and index `filmIor` over a base of reflectance `baseF0`, seen from
/// air at `cosTheta` to the normal. Returns `baseF0`'s Schlick reflectance when `thickness` is zero.
float3 evaluateThinFilmReflectance(float cosTheta, float thickness, float filmIor, float3 baseF0)
{
    if (thickness <= 0.0f)
    {
        return thinFilmSchlick(baseF0, cosTheta);
    }
    // The film's index fades to air as it thins, so the first interface vanishes smoothly.
    const float eta2 = lerp(1.0f, filmIor, smoothstep(0.0f, kThinFilmFadeThickness, thickness));
    const float sinTheta2Squared = (1.0f / (eta2 * eta2)) * (1.0f - cosTheta * cosTheta);
    const float cosTheta2Squared = 1.0f - sinTheta2Squared;
    if (cosTheta2Squared <= 0.0f)
    {
        return float3(1.0f, 1.0f, 1.0f);   // Total internal reflection inside the film.
    }
    const float cosTheta2 = sqrt(cosTheta2Squared);

    // Air -> film interface; a film denser than air reflects with no phase flip on the way back out.
    const float r12 = thinFilmSchlick(thinFilmIorToF0(eta2, 1.0f), cosTheta).x;
    const float t121 = 1.0f - r12;
    const float phi21 = (eta2 < 1.0f) ? 0.0f : kPi;

    // Film -> base interface; a base less dense than the film flips the phase by pi.
    const float3 baseIor = thinFilmF0ToIor(baseF0);
    const float3 r23 = thinFilmSchlick(thinFilmIorToF0(baseIor, eta2), cosTheta2);
    const float3 phi23 = float3(baseIor.x < eta2 ? kPi : 0.0f, baseIor.y < eta2 ? kPi : 0.0f, baseIor.z < eta2 ? kPi : 0.0f);

    const float opd = 2.0f * eta2 * thickness * cosTheta2;
    const float3 phi = phi21 + phi23;

    // Airy summation: the direct reflection, then pairs of interfering bounces inside the film (two terms suffice).
    const float3 r123 = clamp(r12 * r23, 1.0e-5f, 0.9999f);
    const float3 amplitude123 = sqrt(r123);
    const float3 rs = t121 * t121 * r23 / (1.0f - r123);
    float3 reflectance = r12 + rs;
    float3 cm = rs - t121;
    [unroll] for (uint m = 1u; m <= 2u; ++m)
    {
        cm *= amplitude123;
        reflectance += cm * 2.0f * evaluateThinFilmSensitivity(float(m) * opd, float(m) * phi);
    }
    return saturate(reflectance);
}
