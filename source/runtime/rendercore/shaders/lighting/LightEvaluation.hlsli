// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Analytic light evaluation shared by every shading path (raster, visibility buffer, path tracer).
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"`.
//
// Units: `GpuLight::color` is linear RGB already multiplied by the light's intensity. For a point or spot light that
// intensity is a luminous intensity (candela), so the irradiance at distance d is `color / d^2`; for a directional
// light it is an illuminance (lux) and arrives unchanged. One formula per light type, no per-path unit fix-ups.

#ifndef GP_LIGHT_EVALUATION_HLSLI
#define GP_LIGHT_EVALUATION_HLSLI

// `GpuLightType` values.
static const uint kLightTypeDirectional = 0u;
static const uint kLightTypePoint       = 1u;
static const uint kLightTypeSpot        = 2u;
static const uint kLightTypeArea        = 3u;

/// Analytic GPU light (64 bytes, mirrors `gp::renderer::GpuLight` byte for byte, std430).
struct GpuLight
{
    float3 position;        // World position (point, spot, area).
    float  range;           // Influence radius; the light contributes nothing past it (point, spot).
    float3 direction;       // Unit direction the light travels (directional, spot).
    float  spotCosOuter;    // Cosine of the outer cone half-angle: zero light outside it.
    float3 color;           // Linear RGB times intensity (candela for point/spot, lux for directional).
    float  spotCosInner;    // Cosine of the inner cone half-angle: full light inside it.
    uint   type;            // `kLightType*`.
    uint   shadowIndex;     // Shadow map slot, or `kNoShadowIndex`.
    uint   flags;
    uint   reserved;
};

/// Light arriving at one shading point: unit direction toward the light and the irradiance it carries along it.
struct LightRadiance
{
    float3 L;               // Unit direction from the surface toward the light.
    float3 irradiance;      // Irradiance on a surface facing `L` (multiply by `NoL` and the BRDF).
};

// Inverse-square falloff windowed to reach exactly zero at `range`, so culling a light by its range never pops.
float computeLightDistanceFalloff(float distanceSquared, float range)
{
    const float ratio = distanceSquared / max(range * range, 1e-8f);
    const float window = saturate(1.0f - ratio * ratio);
    return (window * window) / max(distanceSquared, 0.0001f);
}

// Smooth spot cone: 1 inside the inner cone, 0 outside the outer cone, squared smooth ramp in between.
// `cosAngle` is the cosine between the spot axis and the direction from the light to the surface.
float computeSpotConeFalloff(float cosAngle, float cosOuter, float cosInner)
{
    const float ramp = saturate((cosAngle - cosOuter) / max(cosInner - cosOuter, 1e-4f));
    return ramp * ramp;
}

// Evaluates one analytic light at `worldPos`. Area lights return zero irradiance: they are sampled, not evaluated.
LightRadiance evaluateLightRadiance(GpuLight light, float3 worldPos)
{
    LightRadiance result;
    result.L = -light.direction;
    result.irradiance = float3(0.0f, 0.0f, 0.0f);

    if (light.type == kLightTypeDirectional)
    {
        result.irradiance = light.color;
        return result;
    }
    if (light.type != kLightTypePoint && light.type != kLightTypeSpot)
    {
        return result;
    }

    const float3 toLight = light.position - worldPos;
    const float distanceSquared = dot(toLight, toLight);
    result.L = toLight * rsqrt(max(distanceSquared, 1e-8f));
    float attenuation = computeLightDistanceFalloff(distanceSquared, light.range);
    if (light.type == kLightTypeSpot)
    {
        attenuation *= computeSpotConeFalloff(dot(-result.L, light.direction), light.spotCosOuter, light.spotCosInner);
    }
    result.irradiance = light.color * attenuation;
    return result;
}

#endif   // GP_LIGHT_EVALUATION_HLSLI
