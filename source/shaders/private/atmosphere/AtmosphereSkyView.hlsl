// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Sky view table (192x104): radiance seen from the camera in every direction, ground included, disks excluded.
// The sky varies slowly, so this small table replaces an integration per pixel.

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"

AtmosphereViewParams uAtmosphere;

[[vk::binding(1)]] Texture2D<float4> gTransmittance;
[[vk::binding(2)]] Texture2D<float4> gMultiScattering;
[[vk::binding(3)]] SamplerState gLinearClampSampler;
[[vk::binding(4)]] StructuredBuffer<float4> gDistantSkyLight;
[[vk::binding(5)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutSkyView;

static const uint kSkyViewSteps = 32u;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const float height = uAtmosphere.cameraHeight;
    const float3 dir = getSkyViewDirection(uAtmosphere.medium, height, dispatchId.xy);
    AtmosphereSegment segment = clipRayToAtmosphere(uAtmosphere.medium, height, dir.y);

    AtmosphereIntegral sky;
    sky.luminance = float3(0.0f, 0.0f, 0.0f);
    sky.transmittance = float3(1.0f, 1.0f, 1.0f);
    integrateAtmosphere(
        uAtmosphere, height, dir, segment.start, segment.end, kSkyViewSteps, gTransmittance, gMultiScattering,
        gLinearClampSampler, sky
    );
    if (segment.hitsGround)
    {
        sky.luminance += sky.transmittance * evaluateAtmosphereGround(
            uAtmosphere, height, dir, segment.end, gDistantSkyLight[1].rgb, gTransmittance, gLinearClampSampler
        );
    }
    gOutSkyView[dispatchId.xy] = float4(min(sky.luminance, kAtmosphereMaxRadiance), 1.0f);
}
