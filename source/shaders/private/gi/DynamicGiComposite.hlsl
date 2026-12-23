// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Dynamic GI Composite (P6.1–P6.5):
// Adds to `gSceneColorHDR` the indirect light the shading passes left out (`replacesSkyLight` of `DynamicGiStage.hpp`):
//   - P6.1 Screen-Probe indirect diffuse GI (modulated by the diffuse environment weight * bent-normal AO)
//   - P6.3 Spatiotemporally denoised mirror & glossy GI reflections (modulated by the specular environment weight * specAO)
//   - P6.5 Stochastic shadowed many-lights direct contribution (optional blend weight)

#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/material/MaterialLayers.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"

float4x4 uInvViewProj;
float4 uCameraPosAndAmbient;   // xyz = camera world pos, w unused
float4 uIblAndWeights;         // x unused, y = giDiffuseScale, z = giReflectionScale, w = stochasticLightBlend
uint4 uTargetSizeAndFlags;     // xy = width/height, z = hasReflections, w = hasStochasticLights
float4 uReflParams;            // x = maxRoughness, y = pre-exposure of the scene color, zw = reserved

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;
[[vk::binding(3)]] Texture2D<float4> gGBufferB;
[[vk::binding(4)]] Texture2D<float4> gGBufferC;
[[vk::binding(5)]] Texture2D<float4> gBentNormalAO;
[[vk::binding(7)]] SamplerState gLinearClampSampler;
[[vk::binding(8)]] Texture2D<float4> gScreenProbeDiffuseGI;
[[vk::binding(9)]] Texture2D<float4> gGiReflections;
[[vk::binding(10)]] Texture2D<float4> gStochasticDirectLighting;
[[vk::binding(11)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSceneColorHDR;
[[vk::binding(12)]] Texture2DArray<float2> gEnergyLut;   // Layered BSDF energy tables.
[[vk::binding(13)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(14)]] Texture2D<uint2> gAovMaterial;   // `MaterialClosures.hlsli`.
[[vk::binding(15)]] Texture2D<float4> gRoughSpecular;   // Probe light seen through each pixel's reflection lobe.

// Mean screen-space occlusion of open surfaces. The probe rays met their occluders already, so they hold this mean; the
// occlusion only moves light from creases to open parts, which probes 16 pixels apart cannot do.
// shortcut: one mean for every scene, measured against the path tracer (Bistro street and terrace, Sponza); measure it per
// probe if a scene made of creases gets too bright.
static const float kMeanProbeOcclusion = 0.95f;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uTargetSizeAndFlags.x || pixel.y >= uTargetSizeAndFlags.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 1e-6f)
    {
        return;
    }

    const float2 targetSize = float2(uTargetSizeAndFlags.xy);
    const float3 encodedAlbedo = gGBufferA.Load(int3(pixel, 0)).rgb;
    const float3 albedo = encodedAlbedo * encodedAlbedo;
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const float3 gbufferC = gGBufferC.Load(int3(pixel, 0)).xyz;
    const float metallic = gbufferC.x;
    const float roughness = gbufferC.y;
    const float bakedAO = gbufferC.z;

    const float4 bentAoSample = gBentNormalAO.Load(int3(pixel, 0));
    const float ao = bakedAO * bentAoSample.w / kMeanProbeOcclusion;

    const float3 worldPos = reconstructWorldPosition(pixel, targetSize, depth, uInvViewProj);
    const float3 V = normalize(uCameraPosAndAmbient.xyz - worldPos);
    // The same stack the shading passes lit the pixel with.
    float3 shadingTangent;
    const MaterialSlab slab = makeMaterialSlabFromAov(
        gMaterialTable, gAovMaterial.Load(int3(pixel, 0)), albedo, metallic, roughness, shadingTangent
    );
    const MaterialLayersContext layers =
        prepareMaterialLayers(slab, N, V, shadingTangent, gEnergyLut, gLinearClampSampler);
    const MaterialEnvironmentResponse environment = evaluateMaterialEnvironment(layers);
    const float NoV = layers.NoV;
    const float specAO = computeSpecularAO(NoV, ao, roughness);

    float3 color = gSceneColorHDR[pixel].rgb / uReflParams.y;

    // 1. P6.1 Screen-Probe multi-bounce diffuse GI.
    const float3 probeIrradiance = gScreenProbeDiffuseGI.Load(int3(pixel, 0)).rgb;
    const float3 dynamicDiffuse = environment.diffuse * probeIrradiance * ao * uIblAndWeights.y;
    color += dynamicDiffuse;

    // 2. Indirect specular: mirror/glossy lobes read the traced reflections, rougher ones the probe
    // light. The sky itself knows no occluder, so it would shine on indoor and street-level surfaces.
    // Traced rays met their occluders already: only the probe light takes the ambient occlusion.
    const float3 probeSpecular = gRoughSpecular.Load(int3(pixel, 0)).rgb * specAO;
    float3 lobeRadiance = probeSpecular;
    const float lobeRoughness = getReflectionLobeRoughness(slab);
    const float maxReflRoughness = max(uReflParams.x, 0.05f);
    if (uTargetSizeAndFlags.z != 0u && lobeRoughness <= maxReflRoughness)
    {
        const float fadeBand = max(min(0.15f, maxReflRoughness * 0.5f), 0.02f);
        const float reflWeight = saturate((maxReflRoughness - lobeRoughness) / fadeBand);
        lobeRadiance = lerp(probeSpecular, gGiReflections.Load(int3(pixel, 0)).rgb / kGiStorageScale, reflWeight);
    }
    const float3 baseRadiance = (environment.coat > 0.0f) ? probeSpecular : lobeRadiance;
    color += (environment.specular * baseRadiance + environment.coat * lobeRadiance) * uIblAndWeights.z;

    // 3. Optional P6.5 stochastic shadowed many-lights blend.
    if (uTargetSizeAndFlags.w != 0u && uIblAndWeights.w > 0.0f)
    {
        const float3 stochasticDirect = gStochasticDirectLighting.Load(int3(pixel, 0)).rgb;
        color = lerp(color, color + stochasticDirect, saturate(uIblAndWeights.w));
    }

    gSceneColorHDR[pixel] = float4(applyPreExposure(max(color, 0.0f), uReflParams.y), 1.0f);
}
