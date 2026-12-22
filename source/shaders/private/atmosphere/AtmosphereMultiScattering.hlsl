// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Multi-scattering table (32x32): light scattered twice or more at a point, for one unit of illuminance.
// The second order is integrated over the sphere; the later ones repeat it, each dimmer by the share of light the air
// scatters back, so their sum is a geometric series. Depends on the medium alone, like the transmittance.

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"

AtmosphereViewParams uAtmosphere;

[[vk::binding(1)]] Texture2D<float4> gTransmittance;
[[vk::binding(2)]] SamplerState gLinearClampSampler;
[[vk::binding(3)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutMultiScattering;

static const uint kDirectionsPerAxis = 8u;
static const uint kMultiScatteringSteps = 20u;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const AtmosphereMediumParams params = uAtmosphere.medium;
    const float lightMu =
        fromTexelCenters((float(dispatchId.x) + 0.5f) / kAtmosphereMultiScatteringSize.x, kAtmosphereMultiScatteringSize.x) *
            2.0f - 1.0f;
    const float height = max(
        fromTexelCenters((float(dispatchId.y) + 0.5f) / kAtmosphereMultiScatteringSize.y, kAtmosphereMultiScatteringSize.y) *
            params.atmosphereHeight,
        kAtmosphereMinHeight
    );
    const float3 lightDir = float3(sqrt(max(1.0f - lightMu * lightMu, 0.0f)), lightMu, 0.0f);
    const float r = params.bottomRadius + height;

    float3 secondOrder = float3(0.0f, 0.0f, 0.0f);
    float3 returned = float3(0.0f, 0.0f, 0.0f);
    for (uint d = 0u; d < kDirectionsPerAxis * kDirectionsPerAxis; ++d)
    {
        // Stratified directions, uniform over the sphere.
        const float2 u = (float2(d % kDirectionsPerAxis, d / kDirectionsPerAxis) + 0.5f) / float(kDirectionsPerAxis);
        const float mu = 1.0f - 2.0f * u.x;
        const float sinTheta = sqrt(max(1.0f - mu * mu, 0.0f));
        const float phi = 2.0f * kAtmospherePi * u.y;
        const float3 dir = float3(sinTheta * cos(phi), mu, sinTheta * sin(phi));

        const AtmosphereSegment segment = clipRayToAtmosphere(params, height, mu);
        float3 transmittance = float3(1.0f, 1.0f, 1.0f);
        float previous = 0.0f;
        for (uint i = 0u; i < kMultiScatteringSteps; ++i)
        {
            const float x = float(i + 1u) / float(kMultiScatteringSteps);
            const float next = segment.end * x * x;
            const float stepLength = next - previous;
            const float t = 0.5f * (previous + next);
            previous = next;

            const float h = max(getHeightAlongRay(params, height, mu, t), 0.0f);
            const float3 up = (float3(0.0f, r, 0.0f) + dir * t) / (params.bottomRadius + h);
            const AtmosphereMedium medium = sampleAtmosphereMedium(params, h);
            const float3 scattering = medium.rayleigh + medium.mie;
            const float3 stepTransmittance = exp(-medium.extinction * stepLength);
            const float3 weight =
                transmittance * scattering * (1.0f - stepTransmittance) / max(medium.extinction, 1e-9f);
            // Past the first bounce the light has no preferred direction left: an isotropic phase function.
            secondOrder += weight / (4.0f * kAtmospherePi) *
                           sampleTransmittanceToLight(gTransmittance, gLinearClampSampler, params, h, dot(up, lightDir));
            returned += weight;
            transmittance *= stepTransmittance;
        }
        if (segment.hitsGround)
        {
            const float3 up = normalize(float3(0.0f, r, 0.0f) + dir * segment.end);
            const float groundMu = dot(up, lightDir);
            secondOrder += transmittance * params.groundAlbedo / kAtmospherePi * saturate(groundMu) *
                           sampleTransmittanceToLight(gTransmittance, gLinearClampSampler, params, 0.0f, groundMu);
            // Later orders light the ground from every side, and it returns its albedo of them.
            returned += transmittance * params.groundAlbedo;
        }
    }
    const float directionCount = float(kDirectionsPerAxis * kDirectionsPerAxis);
    secondOrder /= directionCount;
    returned /= directionCount;
    gOutMultiScattering[dispatchId.xy] = float4(secondOrder / (1.0f - returned), 1.0f);
}
