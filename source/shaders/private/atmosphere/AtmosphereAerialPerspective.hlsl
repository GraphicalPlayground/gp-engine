// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Aerial perspective: the air between the camera and the scene.
//   buildCS  32x32x16 volume over the screen; slice `k` stores the light added (rgb) and the mean transmittance (a) from
//            the camera to `((k + 1) / 16)^2` of 96 km.
//   applyCS  puts that air in front of every lit pixel, and the sky with the sun's and the moon's disks behind the
//            scene. Runs after every lighting pass, so light added later cannot escape the haze.

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

AtmosphereViewParams uAtmosphere;
float4x4 uInvViewProj;
float4 uCameraPosition;   // xyz: eye, w: pre-exposure of the scene color (apply).
uint4 uTargetSize;        // xy: target size in pixels, z: 1 to write the sky, w: unused.

[[vk::binding(1)]] Texture2D<float4> gTransmittance;
[[vk::binding(2)]] SamplerState gLinearClampSampler;

#if defined(GP_ATMOSPHERE_APPLY)

[[vk::binding(3)]] Texture2D<float4> gSkyView;
[[vk::binding(4)]] Texture3D<float4> gAerialPerspective;
[[vk::binding(5)]] Texture2D<float> gSceneDepth;
[[vk::binding(6)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSceneColor;

/// Covers `coverage` of a pixel showing `sky` with `disk`. The blend happens in display-like values: the disk is so much
/// brighter that a linear blend would show the smallest covered corner as pure white, and the edge as stairs.
float3 blendDisk(float3 sky, float3 disk, float coverage)
{
    const float3 lit = sky + disk;
    const float3 mapped = lerp(sky / (1.0f + computeLuminance(sky)), lit / (1.0f + computeLuminance(lit)), coverage);
    return mapped / max(1.0f - computeLuminance(mapped), 1e-6f);
}

[numthreads(8, 8, 1)]
void applyCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (any(pixel >= uTargetSize.xy))
    {
        return;
    }
    const float2 targetSize = float2(uTargetSize.xy);
    const float depth = gSceneDepth.Load(int3(pixel, 0));
    const float3 toPixel = reconstructWorldPosition(pixel, targetSize, depth, uInvViewProj) - uCameraPosition.xyz;
    if (depth <= 0.0f)
    {
        if (uTargetSize.z != 0u)
        {
            const float3 dir = normalize(toPixel);
            const float3 neighborDir = normalize(
                reconstructWorldPosition(pixel + uint2(1u, 0u), targetSize, depth, uInvViewProj) - uCameraPosition.xyz
            );
            const float3 sky = sampleAtmosphereSky(gSkyView, gLinearClampSampler, uAtmosphere, dir);
            const float4 disk = evaluateAtmosphereDisks(
                gTransmittance, gLinearClampSampler, uAtmosphere, dir, length(neighborDir - dir)
            );
            const float3 color = (disk.a > 0.0f) ? blendDisk(sky, disk.rgb, disk.a) : sky;
            gSceneColor[pixel] = float4(applyPreExposure(color, uCameraPosition.w), 1.0f);
        }
        return;
    }
    const float2 screenUV = (float2(pixel) + 0.5f) / targetSize;
    const float3 color = applyAerialPerspective(
        gAerialPerspective, gLinearClampSampler, screenUV, length(toPixel) * kAtmosphereWorldToKm,
        gSceneColor[pixel].rgb / uCameraPosition.w
    );
    gSceneColor[pixel] = float4(applyPreExposure(color, uCameraPosition.w), 1.0f);
}

#else

[[vk::binding(3)]] Texture2D<float4> gMultiScattering;
[[vk::binding(4)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> gOutAerialPerspective;

static const uint kStepsPerSlice = 2u;

[numthreads(8, 8, 1)]
void buildCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 volumeSize = uint2(kAtmosphereAerialSize.xy);
    const float3 farPoint = reconstructWorldPosition(dispatchId.xy, float2(volumeSize), 0.0f, uInvViewProj);
    const float3 dir = normalize(farPoint - uCameraPosition.xyz);
    const float height = uAtmosphere.cameraHeight;
    const AtmosphereSegment segment = clipRayToAtmosphere(uAtmosphere.medium, height, dir.y);
    // Terrain may lie under the planet's surface: past the ground the ray goes on through sea-level air.
    const float airEnd = segment.hitsGround ? kAtmosphereAerialRange : min(segment.end, kAtmosphereAerialRange);

    AtmosphereIntegral air;
    air.luminance = float3(0.0f, 0.0f, 0.0f);
    air.transmittance = float3(1.0f, 1.0f, 1.0f);
    float previous = min(segment.start, airEnd);
    for (uint slice = 0u; slice < uint(kAtmosphereAerialSize.z); ++slice)
    {
        const float x = float(slice + 1u) / kAtmosphereAerialSize.z;
        const float next = clamp(x * x * kAtmosphereAerialRange, previous, max(airEnd, previous));
        integrateAtmosphere(
            uAtmosphere, height, dir, previous, next, kStepsPerSlice, gTransmittance, gMultiScattering,
            gLinearClampSampler, air
        );
        previous = next;
        gOutAerialPerspective[uint3(dispatchId.xy, slice)] =
            float4(air.luminance, dot(air.transmittance, float3(1.0f, 1.0f, 1.0f) / 3.0f));
    }
}

#endif
