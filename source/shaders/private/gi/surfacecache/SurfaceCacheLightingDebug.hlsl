// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"

uint4 gDebugParams;   ///< xy = output width/height, z = atlas edge in texels, w = page size in texels.

[[vk::binding(1, 0)]] Texture2D<float4> gAlbedoAtlas;
[[vk::binding(2, 0)]] Texture2D<float4> gDirectLightingAtlas;
[[vk::binding(3, 0)]] Texture2D<float4> gIndirectLightingAtlas;
[[vk::binding(4, 0)]] Texture2D<float4> gFinalLightingAtlas;
[[vk::binding(5, 0)]] SamplerState gLinearClampSampler;
[[vk::binding(6, 0)]] RWTexture2D<float4> gOutDebug;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 pixel = dispatchThreadId.xy;
    if (pixel.x >= gDebugParams.x || pixel.y >= gDebugParams.y)
    {
        return;
    }

    // 2x2 split: top-left = Albedo, top-right = DirectLighting, bottom-left = IndirectLighting,
    // bottom-right = FinalLighting.
    uint2 halfSize = max(gDebugParams.xy / 2u, 1u);
    uint quadX = (pixel.x >= halfSize.x) ? 1u : 0u;
    uint quadY = (pixel.y >= halfSize.y) ? 1u : 0u;
    uint2 localPixel = uint2(pixel.x - quadX * halfSize.x, pixel.y - quadY * halfSize.y);
    float2 atlasUv = (float2(localPixel) + 0.5f) / float2(halfSize);

    float3 color = 0.0f;
    if (quadX == 0u && quadY == 0u)
    {
        color = gAlbedoAtlas.SampleLevel(gLinearClampSampler, atlasUv, 0.0f).rgb;
    }
    else if (quadX == 1u && quadY == 0u)
    {
        color = gDirectLightingAtlas.SampleLevel(gLinearClampSampler, atlasUv, 0.0f).rgb;
    }
    else if (quadX == 0u && quadY == 1u)
    {
        color = gIndirectLightingAtlas.SampleLevel(gLinearClampSampler, atlasUv, 0.0f).rgb;
    }
    else
    {
        color = gFinalLightingAtlas.SampleLevel(gLinearClampSampler, atlasUv, 0.0f).rgb;
    }

    if (pixel.x == halfSize.x || pixel.y == halfSize.y)
    {
        color = float3(0.95f, 0.95f, 0.95f);
    }

    gOutDebug[pixel] = float4(color, 1.0f);
}
