// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Analytic light evaluation shared by every shading path (raster, visibility buffer, path tracer).
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"`.
//
// Units: `GpuLight::color` is linear RGB already multiplied by the light's intensity. For a point or spot light that
// intensity is a luminous intensity (candela), so the irradiance at distance d is `color / d^2`; for a directional
// light it is an illuminance (lux) and arrives unchanged; for an area light it is a radiance (nit), emitted by both faces.
// One formula per light type, no per-path unit fix-ups.

#ifndef GP_LIGHT_EVALUATION_HLSLI
#define GP_LIGHT_EVALUATION_HLSLI

// `GpuLightType` values.
static const uint kLightTypeDirectional = 0u;
static const uint kLightTypePoint       = 1u;
static const uint kLightTypeSpot        = 2u;
static const uint kLightTypeArea        = 3u;

/// Angular radius of the sun disk seen from the ground, in radians.
static const float kSunAngularRadius = 0.00465f;

/// Distance reported for a directional light: past any scene.
static const float kDirectionalLightDistance = 1e5f;

/// Analytic GPU light (64 bytes, mirrors `gp::renderer::GpuLight` byte for byte, std430).
struct GpuLight
{
    float3 position;        // World position (point, spot, area).
    float  range;           // Influence radius; the light contributes nothing past it (point, spot). Area: width.
    float3 direction;       // Unit direction the light travels (directional, spot).
    float  spotCosOuter;    // Cosine of the outer cone half-angle: zero light outside it. Area: height.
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

/// Center-relative axes of an area light's width and height (Duff et al. 2017 basis of its normal).
void getAreaLightAxes(float3 normal, out float3 widthAxis, out float3 heightAxis)
{
    const float signZ = (normal.z >= 0.0f) ? 1.0f : -1.0f;
    const float a = -rcp(signZ + normal.z);
    const float b = normal.x * normal.y * a;
    widthAxis = float3(1.0f + signZ * normal.x * normal.x * a, signZ * b, -signZ * normal.x);
    heightAxis = float3(b, signZ + normal.y * normal.y * a, -normal.y);
}

/// Draws one point of `light` for next event estimation: `irradiance` is already divided by the point's density, so
/// averaging it over uniform `u` gives the light's irradiance. Point, spot and directional lights ignore `u`.
/// @param[out] outDistance Distance from `worldPos` to the point: how far a shadow ray must look.
LightRadiance sampleLightRadiance(GpuLight light, float3 worldPos, float2 u, out float outDistance)
{
    if (light.type != kLightTypeArea)
    {
        outDistance =
            (light.type == kLightTypeDirectional) ? kDirectionalLightDistance : length(light.position - worldPos);
        return evaluateLightRadiance(light, worldPos);
    }

    float3 widthAxis;
    float3 heightAxis;
    getAreaLightAxes(light.direction, widthAxis, heightAxis);
    const float width = max(light.range, 1e-3f);
    const float height = max(light.spotCosOuter, 1e-3f);
    const float3 samplePos =
        light.position + widthAxis * ((u.x - 0.5f) * width) + heightAxis * ((u.y - 0.5f) * height);
    const float3 toLight = samplePos - worldPos;
    const float distanceSquared = max(dot(toLight, toLight), 1e-6f);
    outDistance = sqrt(distanceSquared);

    LightRadiance result;
    result.L = toLight / outDistance;
    result.irradiance = light.color * (abs(dot(light.direction, result.L)) * width * height / distanceSquared);
    return result;
}

#endif   // GP_LIGHT_EVALUATION_HLSLI
