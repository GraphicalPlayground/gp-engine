// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Metallic-roughness BRDF shared by every raster shading path (deferred lighting, visibility-buffer shading).
//
//   specular = D_GGX * V_SmithGGXCorrelated * F_Schlick   (Cook-Torrance, with the 1 / (4 NoL NoV) folded into V)
//   diffuse  = (1 - F) * (1 - metallic) * albedo / pi    (Lambert)
//
// Also the single lobes the layered BSDF (`/Engine/RenderCore/material/MaterialLayers.hlsli`) stacks: anisotropic GGX,
// "Charlie" sheen, the exact dielectric Fresnel, and visible-normal sampling for the energy integrals.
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

/// Smith masking `G1(v)` of the GGX distribution for a direction with cosine `NoX` to the normal.
float smithG1GGX(float NoX, float alpha)
{
    const float alphaSquared = alpha * alpha;
    return 2.0f * NoX / max(NoX + sqrt(alphaSquared + (1.0f - alphaSquared) * NoX * NoX), 0.0001f);
}

/// Anisotropic GGX `D(h)`; `ToH`, `BoH`, `NoH` are the half vector in the (tangent, bitangent, normal) frame.
float distributionGGXAniso(float ToH, float BoH, float NoH, float alphaT, float alphaB)
{
    const float alphaArea = alphaT * alphaB;
    const float3 scaled = float3(alphaB * ToH, alphaT * BoH, alphaArea * NoH);
    const float ratio = alphaArea / dot(scaled, scaled);
    return alphaArea * ratio * ratio / kPi;
}

/// Anisotropic height-correlated Smith visibility (Heitz 2014); equals the isotropic form when `alphaT == alphaB`.
float visibilitySmithGGXCorrelatedAniso(float3 viewTbn, float3 lightTbn, float alphaT, float alphaB)
{
    const float lambdaV = lightTbn.z * length(float3(alphaT * viewTbn.x, alphaB * viewTbn.y, viewTbn.z));
    const float lambdaL = viewTbn.z * length(float3(alphaT * lightTbn.x, alphaB * lightTbn.y, lightTbn.z));
    return 0.5f / max(lambdaV + lambdaL, 0.0001f);
}

/// Anisotropic Smith masking `G1(v)`; `directionTbn` is in the (tangent, bitangent, normal) frame.
float smithG1GGXAniso(float3 directionTbn, float alphaT, float alphaB)
{
    const float projected = (alphaT * alphaT * directionTbn.x * directionTbn.x +
                             alphaB * alphaB * directionTbn.y * directionTbn.y) /
                            max(directionTbn.z * directionTbn.z, 0.000001f);
    return 2.0f / (1.0f + sqrt(1.0f + projected));
}

/// Samples a GGX microfacet normal from the distribution of normals visible from `viewTbn` (spherical caps, Dupuy &
/// Benyoub 2023). `viewTbn.z > 0`; the result is in the same frame. The reflected direction's density is
/// `G1(V) D(h) / (4 NoV)`.
float3 sampleGGXVisibleNormal(float3 viewTbn, float alphaT, float alphaB, float2 u)
{
    const float3 hemisphereView = normalize(float3(alphaT * viewTbn.x, alphaB * viewTbn.y, viewTbn.z));
    const float phi = 2.0f * kPi * u.x;
    const float z = (1.0f - u.y) * (1.0f + hemisphereView.z) - hemisphereView.z;
    const float sinTheta = sqrt(saturate(1.0f - z * z));
    const float3 hemisphereNormal = float3(sinTheta * cos(phi), sinTheta * sin(phi), z) + hemisphereView;
    return normalize(float3(alphaT * hemisphereNormal.x, alphaB * hemisphereNormal.y, max(hemisphereNormal.z, 0.0f)));
}

// Smallest sheen `alpha`: below it the inverted-Gaussian lobe collapses onto the grazing ring and no LUT resolves it.
static const float kMinSheenAlpha = 0.02f;

/// Sheen `alpha` of a perceptual sheen roughness.
float sheenRoughnessToAlpha(float roughness)
{
    return max(roughness * roughness, kMinSheenAlpha);
}

/// "Charlie" sheen distribution (Estevez & Kulla 2017): an inverted, sine-power lobe that peaks at grazing half vectors,
/// the retro-reflective rim of fabric fibers.
float distributionCharlie(float NoH, float alpha)
{
    const float invAlpha = 1.0f / alpha;
    const float sinSquared = max(1.0f - NoH * NoH, 0.0f);
    return (2.0f + invAlpha) * pow(sinSquared, 0.5f * invAlpha) / (2.0f * kPi);
}

/// Sheen visibility (Neubelt & Pettineo 2013): a smooth stand-in for the fiber shadowing term.
float visibilitySheen(float NoV, float NoL)
{
    return 1.0f / max(4.0f * (NoL + NoV - NoL * NoV), 0.0001f);
}

/// Exact unpolarized Fresnel reflectance of a dielectric interface; `eta = n_transmitted / n_incident`. Returns 1
/// under total internal reflection.
float fresnelDielectric(float cosIncident, float eta)
{
    const float sinTransmittedSquared = (1.0f - cosIncident * cosIncident) / (eta * eta);
    if (sinTransmittedSquared >= 1.0f)
    {
        return 1.0f;
    }
    const float cosTransmitted = sqrt(1.0f - sinTransmittedSquared);
    const float rs = (cosIncident - eta * cosTransmitted) / (cosIncident + eta * cosTransmitted);
    const float rp = (eta * cosIncident - cosTransmitted) / (eta * cosIncident + cosTransmitted);
    return 0.5f * (rs * rs + rp * rp);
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
