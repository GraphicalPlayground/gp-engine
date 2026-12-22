// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `Atmosphere.tests.cpp` (binding contract: `support/ShaderProbe.hpp`): brute-force sky radiance.
// Photons are followed one by one through the air (delta tracking, one color channel at a time, light sampled at every
// collision, the ground a Lambertian reflector), so every scattering order is there and no table is read.
//   inputs   [0] (unit view direction, camera height in km)   [1] (unit direction toward the light, random seed)
//            [2..7] `AtmosphereMediumParams`, whose `pad.x` is the distance of a black wall in km (0: none)
//   results  [0] (mean radiance per unit of illuminance, 0)

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;

static const uint kSamplesPerChannel = 512u;
static const uint kMaxCollisions = 256u;
static const uint kMaxOrders = 48u;
static const uint kShadowSteps = 40u;

static uint gs_state;

float nextRandom()
{
    gs_state = gs_state * 747796405u + 2891336453u;
    const uint word = ((gs_state >> ((gs_state >> 28u) + 4u)) ^ gs_state) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8u) / 16777216.0f;
}

float3 aroundAxis(float3 axis, float cosTheta)
{
    const float phi = 2.0f * kAtmospherePi * nextRandom();
    const float sinTheta = sqrt(max(1.0f - cosTheta * cosTheta, 0.0f));
    const float3 helper = (abs(axis.y) < 0.9f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 t = normalize(cross(helper, axis));
    return normalize((t * cos(phi) + cross(axis, t) * sin(phi)) * sinTheta + axis * cosTheta);
}

/// Transmittance from a point to the light's center, marched. The planet is opaque.
float marchToLight(AtmosphereMediumParams params, float height, float mu, uint channel)
{
    if (getDistanceToGround(params, height, mu) >= 0.0f)
    {
        return 0.0f;
    }
    const float end = getDistanceToTop(params, height, mu);
    float depth = 0.0f;
    float previous = 0.0f;
    for (uint i = 0u; i < kShadowSteps; ++i)
    {
        const float x = float(i + 1u) / float(kShadowSteps);
        const float next = end * x * x;
        const float h = max(getHeightAlongRay(params, height, mu, 0.5f * (previous + next)), 0.0f);
        depth += sampleAtmosphereMedium(params, h).extinction[channel] * (next - previous);
        previous = next;
    }
    return exp(-depth);
}

float tracePath(AtmosphereMediumParams params, float height, float3 dir, float3 lightDir, uint channel)
{
    const float majorant =
        params.rayleighScattering[channel] + params.mieScattering[channel] + params.mieAbsorption[channel] +
        params.ozoneAbsorption[channel];
    // The path lives in a frame whose +Y is the zenith of its last vertex, so heights keep their precision.
    float radiance = 0.0f;
    float throughput = 1.0f;
    for (uint order = 0u; order < kMaxOrders; ++order)
    {
        const float ground = getDistanceToGround(params, height, dir.y);
        const float end = (ground >= 0.0f) ? ground : getDistanceToTop(params, height, dir.y);
        float t = 0.0f;
        AtmosphereMedium medium;
        bool isCollision = false;
        float h = height;
        for (uint i = 0u; i < kMaxCollisions; ++i)
        {
            t -= log(1.0f - nextRandom()) / majorant;
            if (t >= end)
            {
                break;
            }
            h = max(getHeightAlongRay(params, height, dir.y, t), 0.0f);
            medium = sampleAtmosphereMedium(params, h);
            if (nextRandom() * majorant < medium.extinction[channel])
            {
                isCollision = true;
                break;
            }
        }
        if (order == 0u && params.pad.x > 0.0f && min(t, end) >= params.pad.x)
        {
            break;
        }
        if (!isCollision && ground < 0.0f)
        {
            break;
        }
        if (!isCollision)
        {
            t = end;
            h = 0.0f;
        }
        // Rotate the frame onto the new vertex's zenith.
        const float3 up = normalize(float3(0.0f, params.bottomRadius + height, 0.0f) + dir * t);
        const float3 side = (abs(up.y) < 0.9f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
        const float3 tangent = normalize(cross(side, up));
        const float3 bitangent = cross(up, tangent);
        dir = float3(dot(dir, tangent), dot(dir, up), dot(dir, bitangent));
        lightDir = float3(dot(lightDir, tangent), dot(lightDir, up), dot(lightDir, bitangent));
        height = h;

        if (isCollision)
        {
            const float rayleigh = medium.rayleigh[channel];
            const float mie = medium.mie[channel];
            throughput *= (rayleigh + mie) / medium.extinction[channel];
            const float cosLight = dot(dir, lightDir);
            const float phase =
                (rayleigh * evaluateRayleighPhase(cosLight) + mie * evaluateMiePhase(cosLight, params.miePhaseG)) /
                (rayleigh + mie);
            radiance += throughput * phase * marchToLight(params, height, lightDir.y, channel);
            if (nextRandom() * (rayleigh + mie) < rayleigh)
            {
                const float cosTheta = 1.0f - 2.0f * nextRandom();
                dir = aroundAxis(dir, cosTheta);
                throughput *= evaluateRayleighPhase(cosTheta) * 4.0f * kAtmospherePi;
            }
            else
            {
                // Henyey-Greenstein, weighted to the phase function in use.
                const float g = params.miePhaseG;
                const float s = (1.0f - g * g) / (1.0f - g + 2.0f * g * nextRandom());
                const float cosTheta = clamp((1.0f + g * g - s * s) / (2.0f * g), -1.0f, 1.0f);
                const float d = 1.0f + g * g - 2.0f * g * cosTheta;
                const float pdf = (1.0f - g * g) / (4.0f * kAtmospherePi * d * sqrt(d));
                dir = aroundAxis(dir, cosTheta);
                throughput *= evaluateMiePhase(cosTheta, g) / pdf;
            }
        }
        else
        {
            throughput *= params.groundAlbedo[channel];
            radiance += throughput / kAtmospherePi * saturate(lightDir.y) * marchToLight(params, 0.0f, lightDir.y, channel);
            dir = aroundAxis(float3(0.0f, 1.0f, 0.0f), sqrt(1.0f - nextRandom()));
        }
    }
    return radiance;
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const uint base = i * 128u;
    const float4 view = asfloat(gCases.Load4(base));
    const float4 light = asfloat(gCases.Load4(base + 16u));
    const AtmosphereMediumParams params = gCases.Load<AtmosphereMediumParams>(base + 32u);
    gs_state = asuint(light.w) * 2654435761u + 12345u;

    float3 mean = float3(0.0f, 0.0f, 0.0f);
    for (uint channel = 0u; channel < 3u; ++channel)
    {
        for (uint s = 0u; s < kSamplesPerChannel; ++s)
        {
            mean[channel] += tracePath(params, view.w, view.xyz, light.xyz, channel);
        }
    }
    gResults[i] = float4(mean / float(kSamplesPerChannel), 0.0f);
}
