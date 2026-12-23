// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"

uint4 gTileRect;          ///< xy = atlas pixel origin, zw = tile width/height.
float4 gSurfaceAlbedo;    ///< rgb = linear albedo, a = opacity (1 = valid surface texel).
float4 gSurfaceNormal;    ///< xyz = unit world normal, w = linear depth in [0, 1].
float4 gSurfaceEmissive;  ///< rgb = linear emissive radiance, w = unused.

[[vk::binding(1, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gOutAlbedoAtlas;
[[vk::binding(2, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gOutNormalAtlas;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutEmissiveAtlas;
[[vk::binding(4, 0)]] [[vk::image_format("r16")]] RWTexture2D<float> gOutDepthAtlas;

[numthreads(8, 8, 1)]
void captureCardCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= gTileRect.z || dispatchThreadId.y >= gTileRect.w)
    {
        return;
    }

    uint2 atlasPixel = gTileRect.xy + dispatchThreadId.xy;
    float3 unitNormal = normalize(gSurfaceNormal.xyz);

    gOutAlbedoAtlas[atlasPixel] = gSurfaceAlbedo;
    gOutNormalAtlas[atlasPixel] = float4(unitNormal * 0.5f + 0.5f, 1.0f);
    gOutEmissiveAtlas[atlasPixel] = float4(gSurfaceEmissive.rgb, 1.0f);
    gOutDepthAtlas[atlasPixel] = saturate(gSurfaceNormal.w);
}
