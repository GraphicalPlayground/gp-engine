// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"

uint4 gAtlasAndCardParams;   ///< x = atlasWidth, y = atlasHeight, z = pageSize, w = cardCount.

[[vk::binding(1, 0)]] StructuredBuffer<SurfaceCacheCardGpu> gCards;
[[vk::binding(2, 0)]] Texture2D<float4> gDirectLighting;
[[vk::binding(3, 0)]] Texture2D<float4> gIndirectLighting;
[[vk::binding(4, 0)]] Texture2D<float4> gEmissiveAtlas;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutFinalLighting;

[numthreads(8, 8, 1)]
void combineLightingCS(uint3 dispatchThreadId : SV_DispatchThreadID)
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

    float4 direct = gDirectLighting.Load(int3(atlasPixel, 0));
    float4 indirect = gIndirectLighting.Load(int3(atlasPixel, 0));
    float3 emissive = gEmissiveAtlas.Load(int3(atlasPixel, 0)).rgb;

    gOutFinalLighting[atlasPixel] = float4(direct.rgb + indirect.rgb + emissive, direct.a);
}
