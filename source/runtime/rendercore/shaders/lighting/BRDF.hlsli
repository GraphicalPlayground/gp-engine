// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Metallic-roughness BRDF shared by every raster shading path (deferred lighting, visibility-buffer shading).
//
//   specular = D_GGX * V_SmithGGXCorrelated * F_Schlick   (Cook-Torrance, with the 1 / (4 NoL NoV) folded into V)
//   diffuse  = (1 - F) * (1 - metallic) * albedo / pi    (Lambert)
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/lighting/BRDF.hlsli"`.

#pragma once

#include "/Engine/RenderCore/math/MathConstants.hlsli"

// Dielectric reflectance at normal incidence (4%), the `f0` of every non-metal.
static const float kDielectricF0 = 0.04f;

// Smallest GGX `alpha`: a mirror-smooth surface keeps a visible highlight instead of a zero-width spike.
static const float kMinGgxAlpha = 0.002f;

/// GGX / Trowbridge-Reitz normal distribution `D(h)` for `alpha = roughness^2`.
float distributionGGX(float NoH, float alpha)
{
    const float alphaSquared = alpha * alpha;
    const float denominator = NoH * NoH * (alphaSquared - 1.0f) + 1.0f;
    return alphaSquared / (kPi * denominator * denominator);
}

/// Height-correlated Smith visibility `G / (4 NoL NoV)` (Heitz 2014), floored to stay finite at grazing angles.
float visibilitySmithGGXCorrelated(float NoV, float NoL, float alpha)
{
    const float alphaSquared = alpha * alpha;
    const float lambdaV = NoL * sqrt(NoV * NoV * (1.0f - alphaSquared) + alphaSquared);
    const float lambdaL = NoV * sqrt(NoL * NoL * (1.0f - alphaSquared) + alphaSquared);
    return 0.5f / max(lambdaV + lambdaL, 0.0001f);
}

/// Schlick's Fresnel approximation: `f0` at normal incidence, white at grazing.
float3 fresnelSchlick(float VoH, float3 f0)
{
    return f0 + (1.0f - f0) * pow(1.0f - VoH, 5.0f);
}

/// Analytical split-sum environment BRDF (Lazarov 2013, Karis 2014): scale and bias applied to `f0`.
float3 envBRDFApprox(float3 f0, float roughness, float NoV)
{
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    const float4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28f * NoV)) * r.x + r.y;
    const float2 ab = float2(-1.04f, 1.04f) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

/// Roughness-aware specular occlusion derived from diffuse AO (Lagarde 2014).
float computeSpecularAO(float NoV, float ao, float roughness)
{
    return saturate(pow(NoV + ao, exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);
}

/// Radiance reflected toward `V` by one light whose irradiance on a surface facing `L` is `lightColor`.
/// Returns zero when the light is behind the surface (`N.L <= 0`).
float3 evaluateBRDF(float3 N, float3 V, float3 L, float3 albedo, float metallic, float roughness, float3 lightColor)
{
    const float NoL = saturate(dot(N, L));
    if (NoL <= 0.0f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 H = normalize(V + L);
    const float NoV = max(dot(N, V), 0.0001f);
    const float NoH = saturate(dot(N, H));
    const float VoH = saturate(dot(V, H));

    const float alpha = max(roughness * roughness, kMinGgxAlpha);
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
    const float3 F = fresnelSchlick(VoH, f0);
    const float3 specular = distributionGGX(NoH, alpha) * visibilitySmithGGXCorrelated(NoV, NoL, alpha) * F;
    const float3 diffuse = (1.0f - F) * (1.0f - metallic) * albedo / kPi;
    return (diffuse + specular) * lightColor * NoL;
}
