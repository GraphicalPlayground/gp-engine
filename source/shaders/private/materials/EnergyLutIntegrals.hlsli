// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The integrals behind the energy LUT (`/Engine/RenderCore/material/EnergyConservation.hlsli`), shared by
// `BuildEnergyLut.hlsl`, which bakes them, and `debug/FurnaceTest.hlsl`, which re-runs them on a finer grid to check
// the baked table.
//
// Every integral uses the same lobe functions the shading code evaluates (`BRDF.hlsli`), on a stratified sample grid,
// so the tables carry no sampling noise and a white furnace closes to within the grid error. Specular-type integrals
// sample visible normals (Dupuy & Benyoub 2023), whose estimator for a GGX lobe reduces to `G2 / G1(V)`: smooth even
// for a mirror-like lobe. Sheen has no such sampler, so it integrates over a uniform hemisphere grid.

#pragma once

#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/material/EnergyConservation.hlsli"

static const uint kEnergyLutSpecularGrid = 64u;   // Visible-normal samples per axis of a split-sum integral.
static const uint kEnergyLutAverageSteps = 32u;    // Midpoint steps over `N.V` of the hemispherical average.
static const uint kEnergyLutAverageGrid = 32u;     // Samples per axis at each of those steps.
static const uint kEnergyLutGlassGrid = 64u;       // Visible-normal samples per axis of a glass integral.
static const uint kEnergyLutSheenGrid = 128u;      // Hemisphere samples per axis of a sheen integral.

/// View direction in the tangent frame (normal = +z) with cosine `NoV`.
float3 makeTangentFrameView(float NoV)
{
    return float3(sqrt(saturate(1.0f - NoV * NoV)), 0.0f, NoV);
}

/// Centre of stratum (`i`, `j`) of a `grid x grid` partition of the unit square.
float2 getStratumCenter(uint i, uint j, uint grid)
{
    return (float2(i, j) + 0.5f) / float(grid);
}

/// Split-sum terms (A, B) of a GGX lobe: its directional albedo under Schlick's Fresnel is `f0 * A + B`.
float2 integrateSpecularSplitSum(float NoV, float roughness, uint grid)
{
    const float alpha = max(roughness * roughness, kMinGgxAlpha);
    const float3 V = makeTangentFrameView(NoV);
    const float maskingView = smithG1GGX(NoV, alpha);
    float2 sum = float2(0.0f, 0.0f);
    for (uint j = 0u; j < grid; ++j)
    {
        for (uint i = 0u; i < grid; ++i)
        {
            const float3 H = sampleGGXVisibleNormal(V, alpha, alpha, getStratumCenter(i, j, grid));
            const float3 L = reflect(-V, H);
            if (L.z <= 0.0f)
            {
                continue;
            }
            // f * N.L / pdf with pdf = G1(V) D / (4 N.V); D cancels, leaving 4 N.V N.L Vis / G1(V) = G2 / G1(V).
            const float weight = 4.0f * NoV * L.z * visibilitySmithGGXCorrelated(NoV, L.z, alpha) / maskingView;
            const float fresnelWeight = pow(1.0f - saturate(dot(V, H)), 5.0f);
            sum += weight * float2(1.0f - fresnelWeight, fresnelWeight);
        }
    }
    return sum / float(grid * grid);
}

/// Directional albedo of the dielectric (`f0 = 4%`) specular interface, multi-scatter included.
float getDielectricSpecularAlbedo(float NoV, float roughness, uint grid)
{
    const float2 ab = integrateSpecularSplitSum(NoV, roughness, grid);
    return getSpecularDirectionalAlbedo(ab, float3(kDielectricF0, kDielectricF0, kDielectricF0)).x;
}

/// (1 - E_d(N.V), 1 - cosine-weighted average of E_d): the diffuse coupling terms.
float2 integrateDiffuseCoupling(float NoV, float roughness)
{
    float average = 0.0f;
    for (uint k = 0u; k < kEnergyLutAverageSteps; ++k)
    {
        const float mu = (float(k) + 0.5f) / float(kEnergyLutAverageSteps);
        average += getDielectricSpecularAlbedo(mu, roughness, kEnergyLutAverageGrid) * 2.0f * mu;
    }
    average /= float(kEnergyLutAverageSteps);
    return float2(1.0f - getDielectricSpecularAlbedo(NoV, roughness, kEnergyLutSpecularGrid), 1.0f - average);
}

/// Single-scatter reflection + transmission albedo of a rough dielectric interface, `eta = n_below / n_above` seen
/// from the side `V` is on. Uses the separable shadowing `G1(V) G1(L)`, so the visible-normal estimator is `G1(L)`.
float integrateGlassAlbedo(float NoV, float roughness, float eta, uint grid)
{
    const float alpha = max(roughness * roughness, kMinGgxAlpha);
    const float3 V = makeTangentFrameView(NoV);
    float sum = 0.0f;
    for (uint j = 0u; j < grid; ++j)
    {
        for (uint i = 0u; i < grid; ++i)
        {
            const float3 H = sampleGGXVisibleNormal(V, alpha, alpha, getStratumCenter(i, j, grid));
            const float fresnel = fresnelDielectric(saturate(dot(V, H)), eta);
            const float3 reflected = reflect(-V, H);
            if (reflected.z > 0.0f)
            {
                sum += fresnel * smithG1GGX(reflected.z, alpha);
            }
            const float3 transmitted = refract(-V, H, 1.0f / eta);
            if (fresnel < 1.0f && transmitted.z < 0.0f)
            {
                sum += (1.0f - fresnel) * smithG1GGX(-transmitted.z, alpha);
            }
        }
    }
    return sum / float(grid * grid);
}

/// Directional albedo of the white sheen lobe, over a uniform hemisphere grid (pdf `1 / 2pi`).
float integrateSheenAlbedo(float NoV, float roughness, uint grid)
{
    const float alpha = sheenRoughnessToAlpha(roughness);
    const float3 V = makeTangentFrameView(NoV);
    float sum = 0.0f;
    for (uint j = 0u; j < grid; ++j)
    {
        for (uint i = 0u; i < grid; ++i)
        {
            const float2 u = getStratumCenter(i, j, grid);
            const float cosTheta = u.y;
            const float sinTheta = sqrt(1.0f - cosTheta * cosTheta);
            const float phi = 2.0f * kPi * u.x;
            const float3 L = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
            const float3 H = normalize(V + L);
            sum += distributionCharlie(H.z, alpha) * visibilitySheen(NoV, cosTheta) * cosTheta;
        }
    }
    return sum * 2.0f * kPi / float(grid * grid);
}
