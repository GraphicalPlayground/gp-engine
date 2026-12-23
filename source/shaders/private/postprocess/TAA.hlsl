// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Temporal Anti-Aliasing (compute).
// Reprojects last frame's HDR color using the closest-depth 3x3 dilated velocity vector, clips history to the current
// 3x3 neighborhood's YCoCg variance box to suppress ghosting, and blends with Karis luminance weighting.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4x4 uInvViewProj;
float4x4 uPrevViewProj;
float4 uParams;   // x: width, y: height, z: blend factor (e.g. 0.1), w: pre-exposure now / pre-exposure of the history, 0: no history.

[[vk::binding(1)]] Texture2D<float4> gCurrentColor;
[[vk::binding(2)]] Texture2D<float> gSceneDepth;
[[vk::binding(3)]] Texture2D<float2> gVelocity;
[[vk::binding(4)]] Texture2D<float4> gHistoryColor;
[[vk::binding(5)]] SamplerState gLinearClampSampler;
[[vk::binding(6)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutputColor;

// Frames a still pixel averages: two rounds of the 16-frame camera jitter. A shorter history follows the jitter, and the
// whole picture shakes by a fraction of a pixel.
static const float kMaxStillFrames = 32.0f;
// Weight, in frames, of what was gathered in motion (softer) once the pixel stops.
static const float kMovingFrames = 4.0f;
// Still frames before a pixel trusts its history: one round of the jitter.
static const float kTrustedFrames = 16.0f;
// Share of the neighborhood clamp a trusted history gets. The jitter hides thin geometry in some frames; a full clamp then
// drops it from the history and the edge pops.
static const float kTrustedClamp = 0.1f;
// A light switched on or off ends the trust: at least this many of 8 points around the pixel change brightness by this share.
// Hidden thin geometry changes one or two of them.
static const uint kLightChangeVotes = 7u;
static const float kLightChange = 0.35f;
static const int2 kVoteOffsets[8] = {
    int2(-7, -3), int2(-3, 7), int2(3, -7), int2(7, 3), int2(-4, -4), int2(4, -3), int2(-3, 3), int2(4, 4)
};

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

/// @brief Tells a change of light around a still pixel from the camera jitter hiding thin geometry.
bool hasLightChanged(const int2 pixel, const int2 targetSize)
{
    uint votes = 0u;
    [unroll]
    for (uint i = 0u; i < 8u; ++i)
    {
        const int2 tap = clamp(pixel + kVoteOffsets[i], int2(0, 0), targetSize - 1);
        const float now = computeLuminance(gCurrentColor.Load(int3(tap, 0)).rgb);
        const float before = computeLuminance(gHistoryColor.Load(int3(tap, 0)).rgb) * uParams.w;
        votes += (abs(now - before) > kLightChange * max(now, before)) ? 1u : 0u;
    }
    return votes >= kLightChangeVotes;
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
    if (uParams.w <= 0.0f)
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

    // Alpha counts the frames a pixel has averaged.
    const float4 historyAndCount = gHistoryColor.SampleLevel(gLinearClampSampler, historyUV, 0.0f);
    const float3 rawHistory = historyAndCount.rgb * uParams.w;
    const float3 unclampedYCoCg = rgbToYCoCg(tonemapKaris(rawHistory));
    const float3 clampedYCoCg = clamp(unclampedYCoCg, boxMin, boxMax);
    const float3 currentYCoCg = rgbToYCoCg(tonemapKaris(current));

    const bool isStill = dot(velocity, velocity) < 1e-10f;
    const bool keepsHistory = isStill && !hasLightChanged(pixel, targetSize);
    const float frameCount = min(historyAndCount.a + 1.0f, keepsHistory ? kMaxStillFrames : kMovingFrames);
    const float alpha = isStill ? (1.0f / frameCount) : saturate(uParams.z);
    // The count restarts when anything moves over the pixel or its light changes: what is left behind is clamped in full.
    const bool isTrusted = isStill && frameCount >= kTrustedFrames;
    const float3 historyYCoCg = lerp(unclampedYCoCg, clampedYCoCg, isTrusted ? kTrustedClamp : 1.0f);
    // The tone curve hides flicker in motion but darkens a highlight that the jitter moves in and out of the pixel. A still
    // pixel gives every frame the same small weight, so it averages the light itself.
    const float3 history = max(inverseTonemapKaris(yCoCgToRgb(historyYCoCg)), 0.0f);
    const float3 resolved = isTrusted
                                ? lerp(history, current, alpha)
                                : inverseTonemapKaris(yCoCgToRgb(lerp(historyYCoCg, currentYCoCg, alpha)));
    gOutputColor[pixel] = float4(resolved, frameCount);
}
