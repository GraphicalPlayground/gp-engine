// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"
#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"

uint4 gAtlasAndCardParams;     ///< x = atlasWidth, y = atlasHeight, z = pageSize, w = cardCount.
uint4 gTraceAndBounceParams;   ///< x = rayCount, y = maxSteps, z = bounceIndex, w = sdfLevelCount.
float4 gSkyRadianceAndRayBias; ///< rgb = sky radiance on miss, w = ray origin normal bias.
float4 gMaxTraceDistAndClamp;  ///< x = max trace distance, y = indirect energy clamp, zw = reserved.
Clipmap3DLevelParams gLevels[GP_CLIPMAP_3D_MAX_LEVELS];

[[vk::binding(1, 0)]] StructuredBuffer<SurfaceCacheCardGpu> gCards;
[[vk::binding(2, 0)]] Texture2D<float4> gAlbedoAtlas;
[[vk::binding(3, 0)]] Texture2D<float4> gNormalAtlas;
[[vk::binding(4, 0)]] Texture2D<float> gDepthAtlas;
[[vk::binding(5, 0)]] Texture2D<float4> gPrevFinalLighting;
[[vk::binding(6, 0)]] Texture3D<float> gGlobalSdfVolume;
[[vk::binding(7, 0)]] SamplerState gLinearWrapSampler;
[[vk::binding(8, 0)]] SamplerState gLinearClampSampler;
[[vk::binding(9, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutIndirectLighting;

/// @brief Deterministic per-texel 2D hash in `[0, 1)^2` for Cranley-Patterson rotation.
float2 hashTexelSeed(uint2 pixel, uint bounceIndex)
{
    uint h0 = pixel.x * 1664525u + pixel.y * 1013904223u + bounceIndex * 2246822519u;
    uint h1 = pixel.x * 2246822519u ^ (pixel.y * 3266489917u + bounceIndex * 668265263u);
    h0 = (h0 ^ (h0 >> 16u)) * 0x45d9f3bu;
    h1 = (h1 ^ (h1 >> 16u)) * 0x45d9f3bu;
    return float2((h0 & 0x00FFFFFFu) / 16777216.0f, (h1 & 0x00FFFFFFu) / 16777216.0f);
}

[numthreads(8, 8, 1)]
void traceRadiosityCS(uint3 dispatchThreadId : SV_DispatchThreadID)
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
        gOutIndirectLighting[atlasPixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    float3 worldNormal = normalize(gNormalAtlas.Load(int3(atlasPixel, 0)).xyz * 2.0f - 1.0f);
    float linearDepth = gDepthAtlas.Load(int3(atlasPixel, 0));
    float2 cardUv = (float2(dispatchThreadId.xy) + 0.5f) / float2(pageSize, pageSize);
    float3 worldPos = reconstructSurfaceCardWorldPosition(card, cardUv, linearDepth);

    uint rayCount = max(gTraceAndBounceParams.x, 1u);
    uint maxSteps = max(gTraceAndBounceParams.y, 16u);
    uint bounceIndex = gTraceAndBounceParams.z;
    uint sdfLevelCount = gTraceAndBounceParams.w;
    float rayBias = max(gSkyRadianceAndRayBias.w, 1e-3f);
    float maxTraceDist = max(gMaxTraceDistAndClamp.x, rayBias * 2.0f);
    float energyClamp = max(gMaxTraceDistAndClamp.y, 1.0f);

    float2 seed = hashTexelSeed(atlasPixel, bounceIndex);
    float3 rayOrigin = worldPos + worldNormal * rayBias;
    float3 irradianceSum = 0.0f;

    for (uint r = 0u; r < rayCount; ++r)
    {
        float2 u = surfaceCacheR2Sequence(r, seed);
        float3 rayDir = sampleCosineWeightedHemisphere(u, worldNormal);

        GlobalSdfTraceResult trace = sphereTraceGlobalSdf(
            gLevels,
            sdfLevelCount,
            gGlobalSdfVolume,
            gLinearWrapSampler,
            rayOrigin,
            rayDir,
            rayBias,
            maxTraceDist,
            maxSteps
        );

        if (trace.hit)
        {
            float3 hitRadiance = evaluateSurfaceCacheRadianceAtWorldPos(
                trace.hitPos,
                trace.hitNormal,
                gCards,
                gAtlasAndCardParams.w,
                gPrevFinalLighting,
                gLinearClampSampler
            );
            irradianceSum += min(hitRadiance, energyClamp.xxx);
        }
        else
        {
            irradianceSum += gSkyRadianceAndRayBias.rgb;
        }
    }

    // Cosine-weighted hemisphere estimator: L_o = albedo * (1 / N) * sum(L_i).
    float3 indirectRadiance = albedoSample.rgb * (irradianceSum / (float)rayCount);
    gOutIndirectLighting[atlasPixel] = float4(indirectRadiance, 1.0f);
}
