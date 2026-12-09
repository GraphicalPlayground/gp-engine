// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Temporal Anti-Aliasing (compute).
// Reprojects last frame's HDR color using the closest-depth 3x3 dilated velocity vector, clips history to the current
// 3x3 neighborhood's YCoCg variance box to suppress ghosting, and blends with Karis luminance weighting.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4x4 uInvViewProj;
float4x4 uPrevViewProj;
float4 uParams;   // x: width, y: height, z: blend factor (e.g. 0.1), w: 1 if history valid else 0.

[[vk::binding(1)]] Texture2D<float4> gCurrentColor;
[[vk::binding(2)]] Texture2D<float> gSceneDepth;
[[vk::binding(3)]] Texture2D<float2> gVelocity;
[[vk::binding(4)]] Texture2D<float4> gHistoryColor;
[[vk::binding(5)]] SamplerState gLinearClampSampler;
[[vk::binding(6)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutputColor;

float3 rgbToYCoCg(float3 c)
{
    return float3(
        0.25f * c.r + 0.5f * c.g + 0.25f * c.b,
        0.5f * c.r - 0.5f * c.b,
        -0.25f * c.r + 0.5f * c.g - 0.25f * c.b
    );
}

float3 yCoCgToRgb(float3 c)
{
    const float tmp = c.x - c.z;
    return max(float3(tmp + c.y, c.x + c.z, tmp - c.y), 0.0f);
}

float3 tonemapKaris(float3 c)
{
    return c / (1.0f + computeLuminance(c));
}

float3 inverseTonemapKaris(float3 c)
{
    return c / max(1.0f - computeLuminance(c), 0.001f);
}

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchId.xy);
    const int2 targetSize = int2(uParams.xy);
    if (any(pixel >= targetSize))
    {
        return;
    }

    const float3 current = gCurrentColor.Load(int3(pixel, 0)).rgb;
    if (uParams.w < 0.5f)
    {
        gOutputColor[pixel] = float4(current, 1.0f);
        return;
    }

    // Closest-depth 3x3 dilation for velocity (largest depth in Reverse-Z) and 3x3 YCoCg moments for variance clipping.
    float closestDepth = 0.0f;
    int2 closestOffset = int2(0, 0);
    float3 m1 = float3(0.0f, 0.0f, 0.0f);
    float3 m2 = float3(0.0f, 0.0f, 0.0f);

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 tap = clamp(pixel + int2(dx, dy), int2(0, 0), targetSize - 1);
            const float d = gSceneDepth.Load(int3(tap, 0));
            if (d > closestDepth)
            {
                closestDepth = d;
                closestOffset = int2(dx, dy);
            }

            const float3 sampleColor = rgbToYCoCg(tonemapKaris(gCurrentColor.Load(int3(tap, 0)).rgb));
            m1 += sampleColor;
            m2 += sampleColor * sampleColor;
        }
    }

    const float2 uv = (float2(pixel) + 0.5f) / uParams.xy;
    float2 velocity = float2(0.0f, 0.0f);
    if (closestDepth > 0.0f)
    {
        const int2 velPixel = clamp(pixel + closestOffset, int2(0, 0), targetSize - 1);
        velocity = gVelocity.Load(int3(velPixel, 0));
    }
    else
    {
        // Sky reprojection from camera motion alone.
        const float3 farWorld = reconstructWorldPosition(uint2(pixel), uParams.xy, 0.0f, uInvViewProj);
        const float4 prevClip = mul(uPrevViewProj, float4(farWorld, 1.0f));
        if (prevClip.w > 0.0001f)
        {
            const float2 prevUV = ndcToUV(prevClip.xy / prevClip.w);
            velocity = uv - prevUV;
        }
    }

    const float2 historyUV = uv - velocity;
    if (any(historyUV < 0.0f) || any(historyUV > 1.0f))
    {
        gOutputColor[pixel] = float4(current, 1.0f);
        return;
    }

    const float3 mean = m1 * (1.0f / 9.0f);
    const float3 variance = max(m2 * (1.0f / 9.0f) - mean * mean, 0.0f);
    const float3 sigma = sqrt(variance);
    const float gamma = 1.25f;
    const float3 boxMin = mean - gamma * sigma;
    const float3 boxMax = mean + gamma * sigma;

    const float3 rawHistory = gHistoryColor.SampleLevel(gLinearClampSampler, historyUV, 0.0f).rgb;
    const float3 historyYCoCg = clamp(rgbToYCoCg(tonemapKaris(rawHistory)), boxMin, boxMax);
    const float3 currentYCoCg = rgbToYCoCg(tonemapKaris(current));

    const float alpha = saturate(uParams.z);
    const float3 blendedYCoCg = lerp(historyYCoCg, currentYCoCg, alpha);
    const float3 resolved = inverseTonemapKaris(yCoCgToRgb(blendedYCoCg));
    gOutputColor[pixel] = float4(resolved, 1.0f);
}
