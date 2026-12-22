// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Distant sky light: the upper hemisphere seen from the camera, for effects that treat the sky as uniform.
//   [0] mean radiance (global illumination misses, fog)
//   [1] cosine-weighted mean, the irradiance of level ground over pi: under a low sun the sky is brightest at the horizon,
//       which barely lights the ground
//   [2] radiance of the ground below the camera, for the rays that miss the scene downward

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"

AtmosphereViewParams uAtmosphere;

[[vk::binding(1)]] Texture2D<float4> gTransmittance;
[[vk::binding(2)]] Texture2D<float4> gMultiScattering;
[[vk::binding(3)]] SamplerState gLinearClampSampler;
[[vk::binding(4)]] RWStructuredBuffer<float4> gOutDistantSkyLight;

static const uint kSkyDirectionsPerAxis = 8u;
static const uint kSkySteps = 16u;

groupshared float3 gs_radiance[kSkyDirectionsPerAxis * kSkyDirectionsPerAxis];

[numthreads(64, 1, 1)]
void mainCS(uint index : SV_GroupIndex)
{
    // Stratified directions, uniform over the upper hemisphere.
    const float2 u =
        (float2(index % kSkyDirectionsPerAxis, index / kSkyDirectionsPerAxis) + 0.5f) / float(kSkyDirectionsPerAxis);
    const float mu = 1.0f - u.x;
    const float sinTheta = sqrt(max(1.0f - mu * mu, 0.0f));
    const float phi = 2.0f * kAtmospherePi * u.y;
    const float3 dir = float3(sinTheta * cos(phi), mu, sinTheta * sin(phi));

    // Above the air the sky is black: the light its lower edge would see stands in for fog and clouds.
    const float height = min(uAtmosphere.cameraHeight, uAtmosphere.medium.atmosphereHeight);
    const AtmosphereSegment segment = clipRayToAtmosphere(uAtmosphere.medium, height, mu);
    AtmosphereIntegral sky;
    sky.luminance = float3(0.0f, 0.0f, 0.0f);
    sky.transmittance = float3(1.0f, 1.0f, 1.0f);
    integrateAtmosphere(
        uAtmosphere, height, dir, segment.start, segment.end, kSkySteps, gTransmittance, gMultiScattering,
        gLinearClampSampler, sky
    );
    gs_radiance[index] = sky.luminance;
    GroupMemoryBarrierWithGroupSync();

    if (index == 0u)
    {
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float3 weightedSum = float3(0.0f, 0.0f, 0.0f);
        for (uint i = 0u; i < kSkyDirectionsPerAxis * kSkyDirectionsPerAxis; ++i)
        {
            sum += gs_radiance[i];
            // The rows are spaced evenly in cosine, and the mean cosine is one half.
            const float cosine = 1.0f - (float(i % kSkyDirectionsPerAxis) + 0.5f) / float(kSkyDirectionsPerAxis);
            weightedSum += gs_radiance[i] * (2.0f * cosine);
        }
        const float directionCount = float(kSkyDirectionsPerAxis * kSkyDirectionsPerAxis);
        gOutDistantSkyLight[0] = float4(sum / directionCount, 1.0f);
        const float3 groundSky = weightedSum / directionCount;
        gOutDistantSkyLight[1] = float4(groundSky, 1.0f);
        gOutDistantSkyLight[2] = float4(
            evaluateAtmosphereGround(
                uAtmosphere, height, float3(0.0f, -1.0f, 0.0f), height, groundSky, gTransmittance, gLinearClampSampler
            ),
            1.0f
        );
    }
}
