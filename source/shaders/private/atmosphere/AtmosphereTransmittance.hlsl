// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Transmittance table (256x64): share of light that crosses the air from a height, along a zenith angle, to space.
// Depends on the medium alone, so it is built once and kept until the medium changes.

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"

AtmosphereViewParams uAtmosphere;

[[vk::binding(1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutTransmittance;

static const uint kTransmittanceSteps = 80u;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const AtmosphereMediumParams medium = uAtmosphere.medium;
    float height;
    float mu;
    getTransmittanceRay(medium, (float2(dispatchId.xy) + 0.5f) / kAtmosphereTransmittanceSize, height, mu);

    const float end = getDistanceToTop(medium, height, mu);
    float3 opticalDepth = float3(0.0f, 0.0f, 0.0f);
    float previous = 0.0f;
    for (uint i = 0u; i < kTransmittanceSteps; ++i)
    {
        // Steps grow with distance: most of the air is near the ground, where the ray starts.
        const float x = float(i + 1u) / float(kTransmittanceSteps);
        const float next = end * x * x;
        const float h = getHeightAlongRay(medium, height, mu, 0.5f * (previous + next));
        opticalDepth += sampleAtmosphereMedium(medium, h).extinction * (next - previous);
        previous = next;
    }
    gOutTransmittance[dispatchId.xy] = float4(exp(-opticalDepth), 1.0f);
}
