// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Deferred lighting (compute). One thread per pixel in 16x16 groups; each pixel walks the light list of the froxel
// that holds it (`LightGridCommon.hlsli`), and a 64x64 px grid tile keeps neighboring threads on the same list.
//
// Shading model: metallic-roughness PBR.
//   BRDF: `/Engine/RenderCore/lighting/BRDF.hlsli` (GGX specular + Lambert diffuse).
// Lights: every directional light (the first, the sun, with 4-cascade 3x3 PCF shadow maps), froxel-culled point and
//         spot lights (`LightEvaluation.hlsli`), and prefiltered SkyIBL modulated by SSAO and roughness-dependent
//         specular occlusion.

#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/material/MaterialLayers.hlsli"
#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"
#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"

float4x4 uInvViewProj;
CascadeShadowParams uCascadeShadow;   // `params.w`: SkyIBL quadrant texels.
float4 uCameraPosition;     // xyz: eye, w: ambient intensity.
uint4 uTargetSize;          // xy: target width and height in pixels, z: bit 0 VSM shadow mask on, bit 1 GI replaces the sky,
                            // w: asfloat pre-exposure.
LightGridParams uLightGrid;

[[vk::binding(1)]] Texture2D<float4> gGBufferA;
[[vk::binding(2)]] Texture2D<float4> gGBufferB;
[[vk::binding(3)]] Texture2D<float4> gGBufferC;
[[vk::binding(4)]] Texture2D<float4> gGBufferD;
[[vk::binding(5)]] Texture2D<float> gSceneDepth;
[[vk::binding(6)]] StructuredBuffer<uint2> gLightGridCells;
[[vk::binding(7)]] Texture2D<float> gShadowCascade0;
[[vk::binding(8)]] Texture2D<float> gShadowCascade1;
[[vk::binding(9)]] Texture2D<float> gShadowCascade2;
[[vk::binding(10)]] Texture2D<float> gShadowCascade3;
[[vk::binding(11)]] Texture2D<float4> gSSAO;
[[vk::binding(12)]] Texture2D<float4> gSkyIBL;
[[vk::binding(13)]] SamplerState gLinearClampSampler;
[[vk::binding(14)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSceneColor;
[[vk::binding(15)]] StructuredBuffer<uint> gLightGridIndices;
[[vk::binding(16)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(17)]] Texture2D<float> gVsmShadowMask;
[[vk::binding(18)]] Texture2DArray<float2> gEnergyLut;   // Layered BSDF energy tables.
[[vk::binding(19)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(20)]] Texture2D<uint2> gAovMaterial;   // G-buffer E (`MaterialClosures.hlsli`).

[numthreads(GP_SCREEN_TILE_SIZE, GP_SCREEN_TILE_SIZE, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (any(pixel >= uTargetSize.xy))
    {
        return;
    }

    const float2 targetSize = float2(uTargetSize.xy);
    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0f)
    {
        // Sky background sampled from quadrant 0 of the SkyIBL atlas so reflections and sky match identically.
        const float3 farPoint = reconstructWorldPosition(pixel, targetSize, 0.0f, uInvViewProj);
        const float3 viewDir = normalize(farPoint - uCameraPosition.xyz);
        const float2 skyUV = getIBLAtlasUV(octahedralEncode(viewDir), 0u, uCascadeShadow.params.w);
        const float3 sky = gSkyIBL.SampleLevel(gLinearClampSampler, skyUV, 0.0f).rgb;
        gSceneColor[pixel] = float4(applyPreExposure(sky, asfloat(uTargetSize.w)), 1.0f);
        return;
    }

    const float3 encodedAlbedo = gGBufferA.Load(int3(pixel, 0)).rgb;
    const float3 albedo = encodedAlbedo * encodedAlbedo;
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const float3 gbufferC = gGBufferC.Load(int3(pixel, 0)).xyz;
    const float metallic = gbufferC.x;
    const float roughness = gbufferC.y;
    const float bakedAO = gbufferC.z;
    const float3 emissive = gGBufferD.Load(int3(pixel, 0)).rgb;
    const float ssao = gSSAO.Load(int3(pixel, 0)).w;
    const float ao = ssao * bakedAO;

    const float3 worldPos = reconstructWorldPosition(pixel, targetSize, depth, uInvViewProj);
    const float3 toEye = uCameraPosition.xyz - worldPos;
    const float cameraDist = length(toEye);
    const float3 V = toEye / max(cameraDist, 0.0001f);

    // Directional lights light every pixel; the first one is the sun and the only one with shadow maps.
    float3 shadingTangent;
    const MaterialSlab slab = makeMaterialSlabFromAov(
        gMaterialTable, gAovMaterial.Load(int3(pixel, 0)), albedo, metallic, roughness, shadingTangent
    );
    const MaterialLayersContext layers =
        prepareMaterialLayers(slab, N, V, shadingTangent, gEnergyLut, gLinearClampSampler);
    float3 color = float3(0.0f, 0.0f, 0.0f);
    for (uint lightIndex = 0u; lightIndex < uLightGrid.lights.x; ++lightIndex)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[lightIndex], worldPos);
        float shadow = 1.0f;
        if (lightIndex == 0u)
        {
            if ((uTargetSize.z & 1u) != 0u)
            {
                const float vsmShadow = gVsmShadowMask.Load(int3(pixel, 0));
                shadow = (vsmShadow >= 0.0f)
                             ? vsmShadow
                             : evaluateCascadedShadow(
                                   gShadowCascade0,
                                   gShadowCascade1,
                                   gShadowCascade2,
                                   gShadowCascade3,
                                   uCascadeShadow,
                                   worldPos,
                                   N,
                                   cameraDist
                               );
            }
            else
            {
                shadow = evaluateCascadedShadow(
                    gShadowCascade0,
                    gShadowCascade1,
                    gShadowCascade2,
                    gShadowCascade3,
                    uCascadeShadow,
                    worldPos,
                    N,
                    cameraDist
                );
            }
        }
        color += evaluateMaterialLayers(layers, V, lightSample.L, gEnergyLut, gLinearClampSampler) * lightSample.irradiance * shadow;
    }

    // Point and spot lights listed by the froxel holding this pixel.
    const uint2 cellRange = gLightGridCells[computeLightGridCellIndexAtPixel(uLightGrid, pixel, worldPos)];
    for (uint slot = 0u; slot < cellRange.y; ++slot)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[gLightGridIndices[cellRange.x + slot]], worldPos);
        if (any(lightSample.irradiance > 0.0f))
        {
            color += evaluateMaterialLayers(layers, V, lightSample.L, gEnergyLut, gLinearClampSampler) * lightSample.irradiance;
        }
    }

    // Image-based lighting (diffuse irradiance + split-sum prefiltered specular) modulated by SSAO.
    const float NoV = layers.NoV;
    const float3 R = reflect(-V, N);
    const MaterialEnvironmentResponse environment = evaluateMaterialEnvironment(layers);

    const float2 diffUV = getIBLAtlasUV(octahedralEncode(N), 3u, uCascadeShadow.params.w);
    const float3 diffuseIrradiance = gSkyIBL.SampleLevel(gLinearClampSampler, diffUV, 0.0f).rgb;
    const float3 specularRadiance = samplePrefilteredIBL(
        gSkyIBL, gLinearClampSampler, uCascadeShadow.params.w, R, environment.specularRoughness
    );
    float3 coatRadiance = float3(0.0f, 0.0f, 0.0f);
    if (environment.coat > 0.0f)
    {
        coatRadiance = environment.coat *
                       samplePrefilteredIBL(gSkyIBL, gLinearClampSampler, uCascadeShadow.params.w, R, environment.coatRoughness);
    }
    const float specAO = computeSpecularAO(NoV, ao, roughness);

    // Global illumination brings the light of the base lobes itself. Adding the sky here to subtract it there would leave
    // the rounding error of a noon sky in every dark room.
    const float skyWeight = ((uTargetSize.z & 2u) != 0u) ? 0.0f : 1.0f;
    const float3 ambient =
        ((environment.diffuse * diffuseIrradiance * ao + environment.specular * specularRadiance * specAO) * skyWeight +
         coatRadiance * specAO) *
        uCameraPosition.w;
    color += ambient + emissive;

    gSceneColor[pixel] = float4(applyPreExposure(color, asfloat(uTargetSize.w)), 1.0f);
}
