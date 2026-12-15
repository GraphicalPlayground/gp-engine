// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"

float4x4 gInvViewProjection;
float4 gCameraPositionAndMaxDist;   ///< xyz = camera position, w = max trace distance.
uint4 gTargetSizeAndLevels;         ///< xy = output width/height, z = clipmap levelCount, w = maxSteps.
Clipmap3DLevelParams gLevels[GP_CLIPMAP_3D_MAX_LEVELS];

[[vk::binding(1, 0)]] Texture3D<float> gGlobalSdfVolume;
[[vk::binding(2, 0)]] SamplerState gLinearWrapSampler;
[[vk::binding(3, 0)]] RWTexture2D<float4> gOutSdfDebug;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 pixel = dispatchThreadId.xy;
    if (pixel.x >= gTargetSizeAndLevels.x || pixel.y >= gTargetSizeAndLevels.y)
    {
        return;
    }

    float2 uv = (float2(pixel) + 0.5f) / float2(gTargetSizeAndLevels.xy);
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    // Reverse-Z (finite or infinite far): z = 0.5 unprojects to a finite point along the view ray.
    float4 midClip = mul(gInvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 midWorld = midClip.xyz / midClip.w;

    float3 rayOrigin = gCameraPositionAndMaxDist.xyz;
    float3 rayDir = normalize(midWorld - rayOrigin);
    float maxDist = gCameraPositionAndMaxDist.w;

    GlobalSdfTraceResult trace = sphereTraceGlobalSdf(
        gLevels,
        gTargetSizeAndLevels.z,
        gGlobalSdfVolume,
        gLinearWrapSampler,
        rayOrigin,
        rayDir,
        0.05f,
        maxDist,
        gTargetSizeAndLevels.w
    );

    if (trace.hit)
    {
        gOutSdfDebug[pixel] = float4(trace.hitNormal * 0.5f + 0.5f, 1.0f);
    }
    else
    {
        gOutSdfDebug[pixel] = float4(0.05f, 0.08f, 0.14f, 0.0f);
    }
}
