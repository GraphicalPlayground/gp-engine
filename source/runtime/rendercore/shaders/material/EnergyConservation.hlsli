// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Multi-scatter energy tables of the layered BSDF.
//
// A microfacet lobe only models light that bounces once off the microsurface. On a rough surface a large part of the
// light bounces two or more times before it leaves, so a single-scatter lobe in a white furnace returns less than it
// received (rough white metal looks grey). The fix is to know, per view angle and roughness, how much energy the lobe
// returns (its directional albedo `E`), and to add back the missing `1 - E` (Kulla & Conty 2017, Turquin 2019).
// Layering needs the same numbers: a slab on top reflects `E`, so the slab below receives `1 - E`.
//
// `E` has no closed form, so `BuildEnergyLut.hlsl` integrates it once at startup into a `32 x 32` R16G16F texture
// array (u: `N.V`, v: perceptual roughness), one layer per lobe family:
//
//   layer 0  specular  (A, B): split-sum GGX integral; `E(f0) = f0 * A + B` for Schlick's Fresnel, `E(1) = A + B`.
//   layer 1  glass     (E_enter, E_exit): rough dielectric reflection + transmission (single scatter) at
//                      `kEnergyLutGlassIor`, from outside and from inside (the inside one includes total reflection).
//   layer 2  diffuse   (1 - E_d(mu), 1 - E_d_avg): energy a dielectric (`f0 = 0.04`) specular interface lets through to
//                      the diffuse base, and its cosine-weighted hemispherical average. Normalizing the light-side
//                      term by the average makes the coupled diffuse lobe integrate to exactly what the interface
//                      transmitted (Kelemen & Szirmay-Kalos 2001).
//   layer 3  sheen     (E_sheen, 0): directional albedo of the white "Charlie" sheen lobe.
//
// Grid point `i` of each axis holds the value `i / (size - 1)`, so the end points `N.V = 1` and roughness `0` / `1`
// are sampled exactly rather than half a texel in.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/material/EnergyConservation.hlsli"`.
// Mirrors `renderer/public/materials/EnergyConservationLut.hpp` (`kEnergyLutSize`, `EnergyLutLayer`); change both.

#pragma once

#define GP_ENERGY_LUT_SIZE              32
#define GP_ENERGY_LUT_LAYER_SPECULAR    0
#define GP_ENERGY_LUT_LAYER_GLASS       1
#define GP_ENERGY_LUT_LAYER_DIFFUSE     2
#define GP_ENERGY_LUT_LAYER_SHEEN       3
#define GP_ENERGY_LUT_LAYER_COUNT       4

// Index of refraction of the glass layer (common glass; transmissive materials with another index rescale it).
static const float kEnergyLutGlassIor = 1.5f;

// Smallest `N.V` the tables integrate: the integrals have no grazing-angle limit, so the first column stands for it.
static const float kEnergyLutMinNoV = 0.001f;

/// Value held by grid point `index` of a LUT axis.
float getEnergyLutGridValue(uint index)
{
    return float(index) / float(GP_ENERGY_LUT_SIZE - 1);
}

/// Texture coordinate of `value` in `[0, 1]` on a LUT axis (the centre of the texel whose grid value it is).
float getEnergyLutCoordinate(float value)
{
    return (saturate(value) * float(GP_ENERGY_LUT_SIZE - 1) + 0.5f) / float(GP_ENERGY_LUT_SIZE);
}

/// Bilinear fetch of one LUT layer at (`NoV`, perceptual `roughness`).
float2 sampleEnergyLut(Texture2DArray<float2> lut, SamplerState linearClamp, uint layer, float NoV, float roughness)
{
    const float3 uvw = float3(getEnergyLutCoordinate(NoV), getEnergyLutCoordinate(roughness), float(layer));
    return lut.SampleLevel(linearClamp, uvw, 0.0f);
}

/// Multi-scatter compensation factor of a GGX lobe whose split-sum terms are `ab`: scales the single-scatter lobe so
/// that a white (`f0 = 1`) lobe returns all energy; colored `f0` keeps its saturation (Turquin 2019).
float3 getSpecularMultiScatterCompensation(float2 ab, float3 f0)
{
    const float energy = max(ab.x + ab.y, 0.0001f);
    return 1.0f + f0 * ((1.0f - energy) / energy);
}

/// Directional albedo of a GGX lobe with Schlick `f0`, multi-scatter included.
float3 getSpecularDirectionalAlbedo(float2 ab, float3 f0)
{
    return (f0 * ab.x + ab.y) * getSpecularMultiScatterCompensation(ab, f0);
}
