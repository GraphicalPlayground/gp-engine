// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Two-pass filmic bloom (compute):
//   - `downsampleCS`: Karis-weighted 13-tap downsample with soft luminance knee into quarter-resolution HDR buffer.
//   - `upsampleCS`  : 9-tap tent filter upsample into half-resolution HDR buffer for smooth, artifact-free glow.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uParams;   // xy: output size, z: threshold (downsample) or filter radius (upsample), w: brightest input (downsample).

static const float kKnee = 0.5f;

[[vk::binding(1)]] Texture2D<float4> gSource;
[[vk::binding(2)]] SamplerState gLinearClampSampler;
[[vk::binding(3)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutput;

float3 applySoftThreshold(float3 color, float threshold, float knee)
{
    const float brightness = max(color.r, max(color.g, color.b));
    const float soft = clamp(brightness - threshold + knee, 0.0f, 2.0f * knee);
    const float softContrib = (soft * soft) / max(4.0f * knee, 0.0001f);
    const float contribution = max(softContrib, brightness - threshold) / max(brightness, 0.0001f);
    return color * saturate(contribution);
}

/// Reads the source, dimming what is brighter than the limit without changing its hue. The sun is thousands of times
/// brighter than white: unbounded, even the faint tail of the filter shows as white, in the square shape of the filter.
float3 sampleBounded(float2 uv)
{
    const float3 color = gSource.SampleLevel(gLinearClampSampler, uv, 0.0f).rgb;
    return color * min(1.0f, uParams.w / max(max(color.r, max(color.g, color.b)), 0.0001f));
}

float karisWeight(float3 color)
{
    return 1.0f / (1.0f + computeLuminance(color));
}

[numthreads(8, 8, 1)]
void downsampleCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    const uint2 outSize = uint2(uParams.xy);
    if (any(pixel >= outSize))
    {
        return;
    }

    const float2 invOut = 1.0f / uParams.xy;
    const float2 uv = (float2(pixel) + 0.5f) * invOut;
    const float2 texel = invOut * 0.5f;

    // 13-tap Call of Duty downsample pattern with Karis firefly suppression.
    const float3 a = sampleBounded(uv + float2(-2.0f, -2.0f) * texel);
    const float3 b = sampleBounded(uv + float2( 0.0f, -2.0f) * texel);
    const float3 c = sampleBounded(uv + float2( 2.0f, -2.0f) * texel);
    const float3 d = sampleBounded(uv + float2(-1.0f, -1.0f) * texel);
    const float3 e = sampleBounded(uv + float2( 1.0f, -1.0f) * texel);
    const float3 f = sampleBounded(uv + float2(-2.0f,  0.0f) * texel);
    const float3 g = sampleBounded(uv);
    const float3 h = sampleBounded(uv + float2( 2.0f,  0.0f) * texel);
    const float3 i = sampleBounded(uv + float2(-1.0f,  1.0f) * texel);
    const float3 j = sampleBounded(uv + float2( 1.0f,  1.0f) * texel);
    const float3 k = sampleBounded(uv + float2(-2.0f,  2.0f) * texel);
    const float3 l = sampleBounded(uv + float2( 0.0f,  2.0f) * texel);
    const float3 m = sampleBounded(uv + float2( 2.0f,  2.0f) * texel);

    const float3 g0 = (d + e + i + j) * 0.25f;
    const float3 g1 = (a + b + f + g) * 0.25f;
    const float3 g2 = (b + c + g + h) * 0.25f;
    const float3 g3 = (f + g + k + l) * 0.25f;
    const float3 g4 = (g + h + l + m) * 0.25f;

    const float w0 = karisWeight(g0) * 0.5f;
    const float w1 = karisWeight(g1) * 0.125f;
    const float w2 = karisWeight(g2) * 0.125f;
    const float w3 = karisWeight(g3) * 0.125f;
    const float w4 = karisWeight(g4) * 0.125f;
    const float3 averaged = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 0.0001f);

    const float3 filtered = applySoftThreshold(averaged, uParams.z, kKnee);
    gOutput[pixel] = float4(filtered, 1.0f);
}

[numthreads(8, 8, 1)]
void upsampleCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    const uint2 outSize = uint2(uParams.xy);
    if (any(pixel >= outSize))
    {
        return;
    }

    const float2 invOut = 1.0f / uParams.xy;
    const float2 uv = (float2(pixel) + 0.5f) * invOut;
    const float2 d = invOut * max(uParams.z, 1.0f);

    // 9-tap tent filter (weights sum to 16).
    float3 sum = gSource.SampleLevel(gLinearClampSampler, uv, 0.0f).rgb * 4.0f;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2(-d.x,  0.0f), 0.0f).rgb * 2.0f;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2( d.x,  0.0f), 0.0f).rgb * 2.0f;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2( 0.0f, -d.y), 0.0f).rgb * 2.0f;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2( 0.0f,  d.y), 0.0f).rgb * 2.0f;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2(-d.x, -d.y), 0.0f).rgb;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2( d.x, -d.y), 0.0f).rgb;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2(-d.x,  d.y), 0.0f).rgb;
    sum += gSource.SampleLevel(gLinearClampSampler, uv + float2( d.x,  d.y), 0.0f).rgb;

    gOutput[pixel] = float4(sum * (1.0f / 16.0f), 1.0f);
}
