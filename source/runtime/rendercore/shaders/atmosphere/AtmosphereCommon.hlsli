// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Physical atmosphere: air, aerosols and ozone around a spherical planet, lit by a sun and a moon.
// Technique: S. Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique", EGSR 2020;
// transmittance mapping from E. Bruneton and F. Neyret, "Precomputed Atmospheric Scattering", EGSR 2008.
//
// Lookup tables, in build order (`shaders/private/atmosphere/`):
//   transmittance     256x64    share of light left from a point to the top of the air    (height, zenith angle)
//   multi-scattering  32x32     light scattered twice or more, per unit of illuminance     (light zenith angle, height)
//   distant sky       1         mean radiance of the upper hemisphere seen from the camera
//   sky view          192x104   radiance seen from the camera                              (azimuth, zenith angle)
//   aerial view       32x32x16  light added and removed in front of the scene              (screen, sqrt(distance))
//
// Every length is in kilometers and every position is a HEIGHT above the ground, never a radius: at 6360 km a 32-bit
// float steps by half a meter, which would swallow a camera standing on the ground. `(r - R)(r + R)` replaces
// `r^2 - R^2` for the same reason.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"`.

#pragma once

#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"

#define GP_ATMOSPHERE_LIGHT_COUNT 2u

static const float kAtmospherePi = 3.14159265f;

static const float2 kAtmosphereTransmittanceSize = float2(256.0f, 64.0f);
static const float2 kAtmosphereMultiScatteringSize = float2(32.0f, 32.0f);
static const float2 kAtmosphereSkyViewSize = float2(192.0f, 104.0f);
static const float3 kAtmosphereAerialSize = float3(32.0f, 32.0f, 16.0f);

/// Distance covered by the aerial view volume.
static const float kAtmosphereAerialRange = 96.0f;

/// World units (meters) to kilometers.
static const float kAtmosphereWorldToKm = 0.001f;

/// Lowest height evaluated: one meter keeps rays from starting on, or under, the ground.
static const float kAtmosphereMinHeight = 0.001f;

/// Brightest value written to a half-float target.
static const float kAtmosphereMaxRadiance = 60000.0f;

/// Mirrors `gp::rendercore::AtmosphereMediumParams` (96 bytes).
struct AtmosphereMediumParams
{
    float3 rayleighScattering;
    float  rayleighScaleHeight;
    float3 mieScattering;
    float  mieScaleHeight;
    float3 mieAbsorption;
    float  miePhaseG;
    float3 ozoneAbsorption;
    float  ozoneCenter;
    float3 groundAlbedo;
    float  ozoneHalfWidth;
    float  bottomRadius;
    float  atmosphereHeight;
    float2 pad;
};

/// Mirrors `gp::rendercore::AtmosphereViewParams::Light` (32 bytes).
struct AtmosphereLight
{
    float3 direction;     // Unit direction toward the light.
    float  pad0;
    float3 illuminance;   // Above the atmosphere.
    float  pad1;
};

/// Mirrors `gp::rendercore::AtmosphereViewParams` (176 bytes).
struct AtmosphereViewParams
{
    AtmosphereMediumParams medium;
    AtmosphereLight lights[GP_ATMOSPHERE_LIGHT_COUNT];
    float  cameraHeight;
    uint   isEnabled;
    float2 pad;
};

/// Coefficients of the medium at one height, per kilometer.
struct AtmosphereMedium
{
    float3 rayleigh;     // Air scattering.
    float3 mie;          // Aerosol scattering.
    float3 extinction;   // Scattering plus absorption.
};

AtmosphereMedium sampleAtmosphereMedium(AtmosphereMediumParams params, float height)
{
    const float h = max(height, 0.0f);
    const float rayleighDensity = exp(-h / params.rayleighScaleHeight);
    const float mieDensity = exp(-h / params.mieScaleHeight);
    const float ozoneDensity = saturate(1.0f - abs(h - params.ozoneCenter) / params.ozoneHalfWidth);

    AtmosphereMedium medium;
    medium.rayleigh = params.rayleighScattering * rayleighDensity;
    medium.mie = params.mieScattering * mieDensity;
    medium.extinction =
        medium.rayleigh + medium.mie + params.mieAbsorption * mieDensity + params.ozoneAbsorption * ozoneDensity;
    return medium;
}

float evaluateRayleighPhase(float cosTheta)
{
    return 3.0f / (16.0f * kAtmospherePi) * (1.0f + cosTheta * cosTheta);
}

/// Cornette-Shanks phase function: Henyey-Greenstein corrected to match air at `g = 0`.
float evaluateMiePhase(float cosTheta, float g)
{
    const float g2 = g * g;
    const float base = max(1.0f + g2 - 2.0f * g * cosTheta, 1e-5f);
    return 3.0f / (8.0f * kAtmospherePi) * (1.0f - g2) * (1.0f + cosTheta * cosTheta) /
           ((2.0f + g2) * base * sqrt(base));
}

/// Squared distance to the planet's center, minus the squared radius of a sphere `sphereHeight` above the ground.
float getAtmosphereSphereGap(AtmosphereMediumParams params, float height, float sphereHeight)
{
    return (height - sphereHeight) * (2.0f * params.bottomRadius + height + sphereHeight);
}

/// Distance to the ground along a ray of zenith cosine `mu`, or -1 when the ray misses it.
float getDistanceToGround(AtmosphereMediumParams params, float height, float mu)
{
    const float b = (params.bottomRadius + height) * mu;
    const float gap = getAtmosphereSphereGap(params, height, 0.0f);
    const float discriminant = b * b - gap;
    return (mu < 0.0f && discriminant >= 0.0f) ? gap / (-b + sqrt(discriminant)) : -1.0f;
}

/// Distance to the point where a ray leaves the air, for a start inside it.
float getDistanceToTop(AtmosphereMediumParams params, float height, float mu)
{
    const float b = (params.bottomRadius + height) * mu;
    const float gap = getAtmosphereSphereGap(params, height, params.atmosphereHeight);
    return max(-b + sqrt(max(b * b - gap, 0.0f)), 0.0f);
}

/// Height reached after `distance` along a ray of zenith cosine `mu`.
float getHeightAlongRay(AtmosphereMediumParams params, float height, float mu, float distance)
{
    const float r = params.bottomRadius + height;
    const float gap =
        distance * (distance + 2.0f * r * mu) + getAtmosphereSphereGap(params, height, 0.0f);
    return gap / (sqrt(max(gap + params.bottomRadius * params.bottomRadius, 0.0f)) + params.bottomRadius);
}

/// Cosine of the horizon's zenith angle: below it a ray hits the ground.
float getHorizonCosine(AtmosphereMediumParams params, float height)
{
    return -sqrt(max(getAtmosphereSphereGap(params, height, 0.0f), 0.0f)) / (params.bottomRadius + height);
}

/// Maps `[0, 1]` onto the texel centers of an axis, so its ends are stored exactly.
float toTexelCenters(float x, float size)
{
    return (0.5f + saturate(x) * (size - 1.0f)) / size;
}

/// Inverse of `toTexelCenters`.
float fromTexelCenters(float u, float size)
{
    return saturate((u * size - 0.5f) / (size - 1.0f));
}

/// Transmittance table coordinates of a ray leaving the air. Resolution gathers at the horizon.
float2 getTransmittanceUV(AtmosphereMediumParams params, float height, float mu)
{
    const float h = clamp(height, 0.0f, params.atmosphereHeight);
    const float horizonAtTop = sqrt(getAtmosphereSphereGap(params, params.atmosphereHeight, 0.0f));
    const float horizonAtPoint = sqrt(max(getAtmosphereSphereGap(params, h, 0.0f), 0.0f));
    const float shortest = params.atmosphereHeight - h;
    const float longest = horizonAtPoint + horizonAtTop;
    const float distance = getDistanceToTop(params, h, mu);
    return float2(
        toTexelCenters((distance - shortest) / max(longest - shortest, 1e-6f), kAtmosphereTransmittanceSize.x),
        toTexelCenters(horizonAtPoint / horizonAtTop, kAtmosphereTransmittanceSize.y)
    );
}

/// Inverse of `getTransmittanceUV`.
void getTransmittanceRay(AtmosphereMediumParams params, float2 uv, out float height, out float mu)
{
    const float horizonAtTop = sqrt(getAtmosphereSphereGap(params, params.atmosphereHeight, 0.0f));
    const float horizonAtPoint = horizonAtTop * fromTexelCenters(uv.y, kAtmosphereTransmittanceSize.y);
    height = horizonAtPoint * horizonAtPoint /
             (sqrt(horizonAtPoint * horizonAtPoint + params.bottomRadius * params.bottomRadius) + params.bottomRadius);
    const float shortest = params.atmosphereHeight - height;
    const float longest = horizonAtPoint + horizonAtTop;
    const float distance = lerp(shortest, longest, fromTexelCenters(uv.x, kAtmosphereTransmittanceSize.x));
    // From the law of cosines, `distance` away from `height` the ray is at the top of the air.
    const float gap = -getAtmosphereSphereGap(params, height, params.atmosphereHeight);
    mu = (distance <= 0.0f) ? 1.0f
                            : clamp((gap - distance * distance) / (2.0f * (params.bottomRadius + height) * distance),
                                    -1.0f, 1.0f);
}

/// Share of a distant light of angular radius `kSunAngularRadius` that reaches `height`: air on the way, and the part of
/// its disk above the horizon.
float3 sampleTransmittanceToLight(
    Texture2D<float4> transmittanceLut, SamplerState linearClampSampler, AtmosphereMediumParams params, float height,
    float mu
)
{
    const float horizonCosine = getHorizonCosine(params, height);
    const float horizonSine = params.bottomRadius / (params.bottomRadius + max(height, 0.0f));
    const float halfWidth = horizonSine * kSunAngularRadius;
    const float visible = smoothstep(-halfWidth, halfWidth, mu - horizonCosine);
    const float2 uv = getTransmittanceUV(params, height, max(mu, horizonCosine));
    return transmittanceLut.SampleLevel(linearClampSampler, uv, 0.0f).rgb * visible;
}

/// Multi-scattering table coordinates.
float2 getMultiScatteringUV(AtmosphereMediumParams params, float height, float mu)
{
    return float2(
        toTexelCenters(mu * 0.5f + 0.5f, kAtmosphereMultiScatteringSize.x),
        toTexelCenters(height / params.atmosphereHeight, kAtmosphereMultiScatteringSize.y)
    );
}

/// Light gathered along one ray.
struct AtmosphereIntegral
{
    float3 luminance;       // Radiance arriving at the ray's start.
    float3 transmittance;   // Share of the light behind the ray's end that arrives.
};

/// A stretch of air crossed by a ray, or an empty one.
struct AtmosphereSegment
{
    float start;
    float end;
    bool  hitsGround;
};

/// Clips a ray of zenith cosine `mu` from `height` (inside or above the air) to the air.
AtmosphereSegment clipRayToAtmosphere(AtmosphereMediumParams params, float height, float mu)
{
    AtmosphereSegment segment;
    segment.start = 0.0f;
    segment.end = 0.0f;
    segment.hitsGround = false;
    if (height > params.atmosphereHeight)
    {
        const float b = (params.bottomRadius + height) * mu;
        const float gap = getAtmosphereSphereGap(params, height, params.atmosphereHeight);
        const float discriminant = b * b - gap;
        if (mu >= 0.0f || discriminant <= 0.0f)
        {
            return segment;
        }
        segment.start = gap / (-b + sqrt(discriminant));
    }
    const float ground = getDistanceToGround(params, height, mu);
    segment.hitsGround = ground >= 0.0f;
    segment.end = segment.hitsGround ? ground : getDistanceToTop(params, height, mu);
    return segment;
}

/// In-scattered radiance per kilometer at one point, toward `-dir`. `up` is the local zenith.
float3 evaluateAtmosphereInScattering(
    AtmosphereViewParams view, AtmosphereMedium medium, float height, float3 up, float3 dir,
    Texture2D<float4> transmittanceLut, Texture2D<float4> multiScatteringLut, SamplerState linearClampSampler
)
{
    float3 scattered = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0u; i < GP_ATMOSPHERE_LIGHT_COUNT; ++i)
    {
        const float mu = dot(up, view.lights[i].direction);
        const float cosTheta = dot(dir, view.lights[i].direction);
        const float3 direct =
            sampleTransmittanceToLight(transmittanceLut, linearClampSampler, view.medium, height, mu) *
            (medium.rayleigh * evaluateRayleighPhase(cosTheta) +
             medium.mie * evaluateMiePhase(cosTheta, view.medium.miePhaseG));
        const float3 multiple =
            multiScatteringLut.SampleLevel(linearClampSampler, getMultiScatteringUV(view.medium, height, mu), 0.0f).rgb *
            (medium.rayleigh + medium.mie);
        scattered += view.lights[i].illuminance * (direct + multiple);
    }
    return scattered;
}

/// Integrates one stretch `[start, end]` of a ray into `result`. Steps grow with distance: the air near the viewer
/// holds the detail.
void integrateAtmosphere(
    AtmosphereViewParams view, float height, float3 dir, float start, float end, uint stepCount,
    Texture2D<float4> transmittanceLut, Texture2D<float4> multiScatteringLut, SamplerState linearClampSampler,
    inout AtmosphereIntegral result
)
{
    const float r = view.medium.bottomRadius + height;
    float previous = start;
    for (uint i = 0u; i < stepCount; ++i)
    {
        const float x = float(i + 1u) / float(stepCount);
        const float next = start + (end - start) * x * x;
        const float stepLength = next - previous;
        const float t = 0.5f * (previous + next);
        previous = next;

        const float h = max(getHeightAlongRay(view.medium, height, dir.y, t), 0.0f);
        const float3 up = (float3(0.0f, r, 0.0f) + dir * t) / (view.medium.bottomRadius + h);
        const AtmosphereMedium medium = sampleAtmosphereMedium(view.medium, h);
        const float3 inScattering = evaluateAtmosphereInScattering(
            view, medium, h, up, dir, transmittanceLut, multiScatteringLut, linearClampSampler
        );
        // Exact integral over the step for constant coefficients.
        const float3 stepTransmittance = exp(-medium.extinction * stepLength);
        result.luminance += result.transmittance * inScattering * (1.0f - stepTransmittance) /
                            max(medium.extinction, 1e-9f);
        result.transmittance *= stepTransmittance;
    }
}

/// Light the ground reflects, `t` along a ray that hits it. `skyRadiance`: cosine-weighted mean of the sky above it.
float3 evaluateAtmosphereGround(
    AtmosphereViewParams view, float height, float3 dir, float t, float3 skyRadiance,
    Texture2D<float4> transmittanceLut, SamplerState linearClampSampler
)
{
    const float r = view.medium.bottomRadius + height;
    const float3 up = normalize(float3(0.0f, r, 0.0f) + dir * t);
    float3 irradiance = skyRadiance * kAtmospherePi;
    for (uint i = 0u; i < GP_ATMOSPHERE_LIGHT_COUNT; ++i)
    {
        const float mu = dot(up, view.lights[i].direction);
        irradiance += view.lights[i].illuminance * saturate(mu) *
                      sampleTransmittanceToLight(transmittanceLut, linearClampSampler, view.medium, 0.0f, mu);
    }
    return irradiance * view.medium.groundAlbedo / kAtmospherePi;
}

/// Sky view table coordinates of `dir`. The rows above and below the horizon form two halves that never blend, and rows
/// gather at the horizon.
float2 getSkyViewUV(AtmosphereMediumParams params, float height, float3 dir)
{
    const float halfRows = kAtmosphereSkyViewSize.y * 0.5f;
    const float horizonAngle = acos(getHorizonCosine(params, height));
    const float angle = acos(clamp(dir.y, -1.0f, 1.0f));
    float row;
    if (angle <= horizonAngle)
    {
        row = 0.5f + (1.0f - sqrt(saturate(1.0f - angle / horizonAngle))) * (halfRows - 1.0f);
    }
    else
    {
        row = halfRows + 0.5f + sqrt(saturate((angle - horizonAngle) / (kAtmospherePi - horizonAngle))) * (halfRows - 1.0f);
    }
    // The zenith has no azimuth: `atan2(0, 0)` is undefined.
    const float azimuth = (abs(dir.x) + abs(dir.z) > 1e-7f) ? atan2(dir.z, dir.x) : 0.0f;
    return float2(
        toTexelCenters(azimuth / (2.0f * kAtmospherePi) + 0.5f, kAtmosphereSkyViewSize.x),
        row / kAtmosphereSkyViewSize.y
    );
}

/// Direction stored in one texel of the sky view table (inverse of `getSkyViewUV`).
float3 getSkyViewDirection(AtmosphereMediumParams params, float height, uint2 texel)
{
    const float halfRows = kAtmosphereSkyViewSize.y * 0.5f;
    const float horizonAngle = acos(getHorizonCosine(params, height));
    float angle;
    if (float(texel.y) < halfRows)
    {
        const float x = 1.0f - float(texel.y) / (halfRows - 1.0f);
        angle = horizonAngle * (1.0f - x * x);
    }
    else
    {
        const float x = (float(texel.y) - halfRows) / (halfRows - 1.0f);
        angle = horizonAngle + (kAtmospherePi - horizonAngle) * x * x;
    }
    const float azimuth = (float(texel.x) / (kAtmosphereSkyViewSize.x - 1.0f) - 0.5f) * 2.0f * kAtmospherePi;
    float sinAngle;
    float cosAngle;
    sincos(angle, sinAngle, cosAngle);
    return float3(sinAngle * cos(azimuth), cosAngle, sinAngle * sin(azimuth));
}

/// Sky and ground radiance along `dir`, without the disks of the sun and the moon.
float3 sampleAtmosphereSky(
    Texture2D<float4> skyViewLut, SamplerState linearClampSampler, AtmosphereViewParams view, float3 dir
)
{
    return skyViewLut.SampleLevel(linearClampSampler, getSkyViewUV(view.medium, view.cameraHeight, dir), 0.0f).rgb;
}

/// Radiance of the sun's and the moon's disks along `dir`, as seen through the air (rgb), and how much of a pixel
/// `pixelAngle` radians wide they cover (a). The radiance is that of the covered part; pass 0 for a single ray.
float4 evaluateAtmosphereDisks(
    Texture2D<float4> transmittanceLut, SamplerState linearClampSampler, AtmosphereViewParams view, float3 dir,
    float pixelAngle
)
{
    const AtmosphereSegment segment = clipRayToAtmosphere(view.medium, view.cameraHeight, dir.y);
    if (segment.hitsGround)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    // From space, the ray meets the air at its top: `mu` there follows from the height gained on the way.
    float height = view.cameraHeight;
    float mu = dir.y;
    if (segment.start > 0.0f)
    {
        height = view.medium.atmosphereHeight;
        mu = (dir.y * (view.medium.bottomRadius + view.cameraHeight) + segment.start) /
             (view.medium.bottomRadius + height);
    }
    const float3 transmittance =
        (segment.end > segment.start)
            ? transmittanceLut.SampleLevel(linearClampSampler, getTransmittanceUV(view.medium, height, mu), 0.0f).rgb
            : float3(1.0f, 1.0f, 1.0f);

    // Limb darkening: the edge of the disk is dimmer; 0.8 is its mean over the disk.
    const float solidAngle = kAtmospherePi * kSunAngularRadius * kSunAngularRadius;
    const float edgeWidth = max(pixelAngle / kSunAngularRadius, 1e-4f);
    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    float coverage = 0.0f;
    for (uint i = 0u; i < GP_ATMOSPHERE_LIGHT_COUNT; ++i)
    {
        // The chord equals the angle at this size, and keeps the digits a cosine this close to one loses.
        const float offset = length(dir - view.lights[i].direction) / kSunAngularRadius;
        const float covered = saturate((1.0f - offset) / edgeWidth + 0.5f);
        if (covered > 0.0f)
        {
            const float limb = 1.0f - 0.6f * (1.0f - sqrt(saturate(1.0f - offset * offset)));
            coverage = max(coverage, covered);
            radiance += view.lights[i].illuminance * (limb / (0.8f * solidAngle));
        }
    }
    return float4(min(radiance * transmittance, kAtmosphereMaxRadiance), coverage);
}

/// Applies the air between the camera and a surface `distanceKm` away, seen at `screenUV`.
float3 applyAerialPerspective(
    Texture3D<float4> aerialLut, SamplerState linearClampSampler, float2 screenUV, float distanceKm, float3 color
)
{
    // shortcut: the air knows no walls, so the first 100 m stay clear and closed rooms stay dark (0.2 % of the sky's light
    // outdoors). It is complete from 400 m on; shadow the volume when larger halls look hazy.
    distanceKm *= smoothstep(0.1f, 0.4f, distanceKm);
    // Slice `k` stores the air up to `((k + 1) / 16)^2` of the range.
    const float w = sqrt(saturate(distanceKm / kAtmosphereAerialRange));
    const float slice = w * kAtmosphereAerialSize.z;
    // Light gathers with distance, not with the slice number: blending by the latter overshoots by up to 11 %.
    const float before = max(floor(slice), 1.0f);
    const float blend = saturate((slice * slice - before * before) / (2.0f * before + 1.0f));
    const float4 air = aerialLut.SampleLevel(
        linearClampSampler, float3(screenUV, (before - 0.5f + blend) / kAtmosphereAerialSize.z), 0.0f
    );
    // Before the first slice the air grows linearly with distance, from none at the camera.
    const float weight = saturate(slice * slice);
    return color * lerp(1.0f, air.a, weight) + air.rgb * weight;
}
