// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Each card texel is the layered BSDF's dielectric base slab (`MaterialLayers.hlsli`): its diffuse lobe receives only
// what the specular interface transmits, `1 - E(N.L)` (energy LUT diffuse layer, `.x`). The cache is view independent,
// and over every view the raster lobe's view side integrates to one, leaving that light-side term alone; a uniform sky
// then returns its hemispherical average (`.y`).

#include "/Engine/RenderCore/material/EnergyConservation.hlsli"
#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"
#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"

static const float GP_SURFACE_CACHE_INV_PI = 0.31830988618f;

// shortcut: cards capture albedo only, so every texel couples through one mid-rough interface; capture roughness into
// the card atlas when glossy surfaces need their own (brighter) diffuse.
static const float kSurfaceCacheInterfaceRoughness = 0.5f;

uint4 gAtlasAndCardParams;            ///< x = atlasWidth, y = atlasHeight, z = pageSize, w = cardCount.
uint4 gSdfParams;                     ///< x = levelCount, y = maxShadowSteps, zw = reserved.
float4 gLightDirectionAndShadowBias;  ///< xyz = unit direction toward light, w = SDF shadow origin bias.
float4 gLightRadianceAndMaxDist;      ///< rgb = linear light radiance, w = max shadow trace distance.
float4 gSkyRadianceAndShadowMode;     ///< rgb = ambient fallback, w = shadow mode (0 = Global SDF, 1 = unshadowed).
Clipmap3DLevelParams gLevels[GP_CLIPMAP_3D_MAX_LEVELS];

[[vk::binding(1, 0)]] StructuredBuffer<SurfaceCacheCardGpu> gCards;
[[vk::binding(2, 0)]] Texture2D<float4> gAlbedoAtlas;
[[vk::binding(3, 0)]] Texture2D<float4> gNormalAtlas;
[[vk::binding(4, 0)]] Texture2D<float4> gEmissiveAtlas;
[[vk::binding(5, 0)]] Texture2D<float> gDepthAtlas;
[[vk::binding(6, 0)]] Texture3D<float> gGlobalSdfVolume;
[[vk::binding(7, 0)]] SamplerState gLinearWrapSampler;
[[vk::binding(8, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutDirectLighting;
[[vk::binding(9, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutFinalLighting;
[[vk::binding(10, 0)]] Texture2DArray<float2> gEnergyLut;
[[vk::binding(11, 0)]] SamplerState gLinearClampSampler;

[numthreads(8, 8, 1)]
void directLightingCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint pageSize = gAtlasAndCardParams.z;
    uint cardId = dispatchThreadId.z;
    if (dispatchThreadId.x >= pageSize || dispatchThreadId.y >= pageSize || cardId >= gAtlasAndCardParams.w)
    {
        return;
    }

    SurfaceCacheCardGpu card = gCards[cardId];
    if (card.atlasUvMinAndScale.z <= 0.0f || card.atlasUvMinAndScale.w <= 0.0f)
    {
        return;
    }

    uint2 pageOrigin = uint2(round(card.atlasUvMinAndScale.xy * float2(gAtlasAndCardParams.xy)));
    uint2 atlasPixel = pageOrigin + dispatchThreadId.xy;

    float4 albedoSample = gAlbedoAtlas.Load(int3(atlasPixel, 0));
    if (albedoSample.a <= 0.0f)
    {
        gOutDirectLighting[atlasPixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gOutFinalLighting[atlasPixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    float3 worldNormal = normalize(gNormalAtlas.Load(int3(atlasPixel, 0)).xyz * 2.0f - 1.0f);
    float3 emissive = gEmissiveAtlas.Load(int3(atlasPixel, 0)).rgb;
    float linearDepth = gDepthAtlas.Load(int3(atlasPixel, 0));

    float2 cardUv = (float2(dispatchThreadId.xy) + 0.5f) / float2(pageSize, pageSize);
    float3 worldPos = reconstructSurfaceCardWorldPosition(card, cardUv, linearDepth);

    float3 lightDir = normalize(gLightDirectionAndShadowBias.xyz);
    float nDotL = saturate(dot(worldNormal, lightDir));

    float visibility = 1.0f;
    if (nDotL > 0.0f && gSkyRadianceAndShadowMode.w < 0.5f && gSdfParams.x > 0u)
    {
        float shadowBias = max(gLightDirectionAndShadowBias.w, 1e-3f);
        float maxShadowDist = max(gLightRadianceAndMaxDist.w, shadowBias * 2.0f);
        uint maxSteps = max(gSdfParams.y, 16u);
        float3 rayOrigin = worldPos + worldNormal * shadowBias;
        GlobalSdfTraceResult shadowTrace = sphereTraceGlobalSdf(
            gLevels,
            gSdfParams.x,
            gGlobalSdfVolume,
            gLinearWrapSampler,
            rayOrigin,
            lightDir,
            shadowBias,
            maxShadowDist,
            maxSteps
        );
        visibility = shadowTrace.hit ? 0.0f : 1.0f;
    }

    const float2 diffuseCoupling = sampleEnergyLut(
        gEnergyLut, gLinearClampSampler, GP_ENERGY_LUT_LAYER_DIFFUSE, max(nDotL, 0.0001f), kSurfaceCacheInterfaceRoughness
    );
    const float3 diffuseReflectance = albedoSample.rgb * GP_SURFACE_CACHE_INV_PI;
    float3 directRadiance =
        diffuseReflectance * gLightRadianceAndMaxDist.rgb * nDotL * visibility * diffuseCoupling.x;
    directRadiance += diffuseReflectance * gSkyRadianceAndShadowMode.rgb * diffuseCoupling.y;

    gOutDirectLighting[atlasPixel] = float4(directRadiance, 1.0f);
    gOutFinalLighting[atlasPixel] = float4(directRadiance + emissive, 1.0f);
}
