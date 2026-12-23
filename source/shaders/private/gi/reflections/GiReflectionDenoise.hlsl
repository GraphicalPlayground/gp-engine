// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.3 Spatiotemporal Glossy Reflection Denoiser.
// Preserves crisp mirror reflections (`roughness <= mirrorRoughnessEps`) while applying a roughness-scaled
// bilateral 3x3 spatial filter to glossy reflections. A still pixel averages its history as it is; in motion the history is
// clamped to the current neighborhood. The output's `w` counts the frames averaged.

#include "/Engine/Shaders/private/deferred/HistoryReprojection.hlsli"
#include "/Engine/Shaders/private/gi/reflections/GiReflectionCommon.hlsli"

uint4 uDimsAndHistory;   // xy = width/height, z = hasHistory, w = frameIndex
float4 uFilterParams;    // x = temporalAlpha, y = depthTol, z = normalMinDot, w = maxRoughness
float4 uClampParams;     // x = varianceClampK, y = mirrorRoughnessEps
float4x4 uInvViewProj;
float4x4 uInvPrevViewProj;

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gWorldNormal;
[[vk::binding(3)]] Texture2D<float4> gMetallicRoughness;
[[vk::binding(4)]] Texture2D<float2> gVelocity;
[[vk::binding(5)]] Texture2D<float4> gRawReflections;
[[vk::binding(6)]] Texture2D<float4> gPrevReflections;
[[vk::binding(7)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutReflections;
[[vk::binding(8)]] Texture2D<float> gPrevSceneDepth;

// Frames of light a still pixel averages.
static const float kMaxStillFrames = 32.0f;

[numthreads(8, 8, 1)]
void denoiseReflectionsCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uDimsAndHistory.x || pixel.y >= uDimsAndHistory.y)
    {
        return;
    }

    const float centerDepth = gSceneDepth.Load(int3(pixel, 0));
    const float4 centerRaw = gRawReflections.Load(int3(pixel, 0));
    if (centerDepth <= 1e-6f)
    {
        gOutReflections[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float roughness = gMetallicRoughness.Load(int3(pixel, 0)).y;
    const float3 centerN = normalize(gWorldNormal.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);

    float3 mean = centerRaw.rgb;
    float3 m2 = centerRaw.rgb * centerRaw.rgb;
    float weightSum = 1.0f;

    // Mirror surfaces bypass spatial blur to stay razor sharp; glossy surfaces gather a 3x3 bilateral neighborhood.
    if (roughness > uClampParams.y)
    {
        const int2 maxCoord = int2(uDimsAndHistory.xy) - 1;
        [unroll]
        for (int dy = -1; dy <= 1; ++dy)
        {
            [unroll]
            for (int dx = -1; dx <= 1; ++dx)
            {
                if (dx == 0 && dy == 0)
                {
                    continue;
                }
                const int2 tap = clamp(int2(pixel) + int2(dx, dy), int2(0, 0), maxCoord);
                const float tapDepth = gSceneDepth.Load(int3(tap, 0));
                if (tapDepth <= 1e-6f)
                {
                    continue;
                }
                const float relDepth = abs(tapDepth - centerDepth) / max(centerDepth, 1e-4f);
                if (relDepth > uFilterParams.y)
                {
                    continue;
                }
                const float3 tapN = normalize(gWorldNormal.Load(int3(tap, 0)).xyz * 2.0f - 1.0f);
                const float ndot = dot(centerN, tapN);
                if (ndot < uFilterParams.z)
                {
                    continue;
                }
                const float tapRough = gMetallicRoughness.Load(int3(tap, 0)).y;
                const float roughW = exp(-abs(tapRough - roughness) * 8.0f);
                const float w = pow(saturate(ndot), 8.0f) * roughW;
                const float3 tapRad = gRawReflections.Load(int3(tap, 0)).rgb;
                mean += tapRad * w;
                m2 += (tapRad * tapRad) * w;
                weightSum += w;
            }
        }
    }

    mean /= max(weightSum, 1e-4f);
    m2 /= max(weightSum, 1e-4f);
    const float3 stddev = sqrt(max(m2 - mean * mean, 0.0f));
    float3 filtered = mean;
    float frameCount = 1.0f;

    // Temporal accumulation with variance-guided neighborhood clamping (`velocity = currentUV - prevUV`).
    // Exact mirrors (`roughness <= mirrorRoughnessEps`) stabilize TAA subpixel jitter when stationary, and jump
    // immediately to alpha = 1.0 under camera motion to avoid reflection-parallax ghosting.
    if (uDimsAndHistory.z != 0u)
    {
        const float2 screenSize = float2(uDimsAndHistory.xy);
        const float2 uv = (float2(pixel) + 0.5f) / screenSize;
        const float2 velocity = gVelocity.Load(int3(pixel, 0));
        const float speed = length(velocity);
        const bool isMirror = (roughness <= uClampParams.y);
        const float3 worldPos = reconstructWorldPosition(pixel, screenSize, centerDepth, uInvViewProj);
        int2 prevPx;
        if ((!isMirror || speed < 1e-4f) &&
            findPreviousSurfacePixel(
                uv - velocity, screenSize, worldPos, centerN, gPrevSceneDepth, uInvPrevViewProj, prevPx
            ))
        {
            const float4 prevRadAndCount = gPrevReflections.Load(int3(prevPx, 0));
            const float3 prevRad = prevRadAndCount.rgb;
            const float3 clampLo = max(mean - stddev * uClampParams.x, 0.0f);
            const float3 clampHi = mean + stddev * uClampParams.x + 0.02f;
            const float3 clampedPrev = clamp(prevRad, clampLo, clampHi);
            const float motionBoost = saturate(speed * 20.0f);
            if (!isMirror && speed < 1e-4f)
            {
                // Rare bright rays lie outside the range of most frames: clamping them away would darken the mean.
                frameCount = min(prevRadAndCount.w + 1.0f, kMaxStillFrames);
                filtered = lerp(prevRad, mean, 1.0f / frameCount);
            }
            else
            {
                const float alpha = isMirror ? 0.35f : lerp(saturate(uFilterParams.x), 0.85f, motionBoost);
                filtered = lerp(clampedPrev, mean, alpha);
            }
        }
    }

    gOutReflections[pixel] = float4(max(filtered, 0.0f), frameCount);
}
