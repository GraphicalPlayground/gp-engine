// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Screen-space ambient occlusion (async compute).
// 16-tap interleaved-gradient-noise-rotated hemisphere sampling in world space around the G-buffer normal, projected
// back into `SceneDepth` with a smooth range-check falloff to prevent foreground silhouette halos.

#include "DeferredCommon.hlsli"

float4x4 uViewProj;
float4x4 uInvViewProj;
float4 uParams;   // x: target width, y: target height, z: world radius, w: intensity.

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferB;
[[vk::binding(3)]] [[vk::image_format("r8")]] RWTexture2D<unorm float> gSSAOOut;

static const uint kSSAOSampleCount = 16u;

// Interleaved Gradient Noise (Jorge Jimenez, Next Generation Post Processing in Call of Duty: Advanced Warfare).
float interleavedGradientNoise(float2 pixel)
{
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

// Golden-angle spiral hemisphere sample in tangent space (+Z along normal).
float3 getHemisphereSample(uint index, float rotationAngle)
{
    const float u = (float(index) + 0.5f) / float(kSSAOSampleCount);
    const float phi = float(index) * 2.39996323f + rotationAngle;
    const float r = sqrt(u);
    const float z = sqrt(max(1.0f - u, 0.04f));
    // Bias samples closer to the center for sharper contact occlusion.
    const float scale = lerp(0.12f, 1.0f, u * u);
    return float3(r * cos(phi), r * sin(phi), z) * scale;
}

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(uParams.xy);
    if (any(pixel >= targetSize))
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0f)
    {
        gSSAOOut[pixel] = 1.0f;
        return;
    }

    const float2 fSize = uParams.xy;
    const float3 worldPos = reconstructWorldPosition(pixel, fSize, depth, uInvViewProj);
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);

    const float3 up = (abs(N.y) < 0.999f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 T = normalize(cross(up, N));
    const float3 B = cross(N, T);

    const float rotationAngle = interleavedGradientNoise(float2(pixel)) * 2.0f * kPi;
    const float radius = max(uParams.z, 0.05f);
    const float intensity = max(uParams.w, 0.0f);

    float occlusion = 0.0f;
    for (uint i = 0u; i < kSSAOSampleCount; ++i)
    {
        const float3 localDir = getHemisphereSample(i, rotationAngle);
        const float3 sampleWorld = worldPos + (T * localDir.x + B * localDir.y + N * localDir.z) * radius;

        const float4 sampleClip = mul(uViewProj, float4(sampleWorld, 1.0f));
        if (sampleClip.w <= 0.0001f)
        {
            continue;
        }

        const float3 sampleNDC = sampleClip.xyz / sampleClip.w;
        const float2 sampleUV = ndcToUV(sampleNDC.xy);
        if (any(sampleUV < 0.0f) || any(sampleUV >= 1.0f))
        {
            continue;
        }

        const int2 samplePixel = clamp(int2(sampleUV * fSize), int2(0, 0), int2(targetSize) - 1);
        const float sampledDepth = gSceneDepth.Load(int3(samplePixel, 0));
        if (sampledDepth <= 0.0f)
        {
            continue;
        }

        const float3 occluderWorld = reconstructWorldPosition(uint2(samplePixel), fSize, sampledDepth, uInvViewProj);
        const float3 toOccluder = occluderWorld - worldPos;
        const float dist = length(toOccluder);
        const float normalProj = dot(toOccluder, N);

        // Occluder must lie in front of the sample (larger depth in Reverse-Z) and within the hemisphere radius.
        const float bias = radius * 0.04f;
        if (sampledDepth > sampleNDC.z && normalProj > bias)
        {
            const float rangeCheck = smoothstep(radius * 1.5f, radius * 0.25f, dist);
            occlusion += rangeCheck;
        }
    }

    const float ao = saturate(1.0f - (occlusion / float(kSSAOSampleCount)) * intensity);
    gSSAOOut[pixel] = ao;
}
