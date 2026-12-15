// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Short-Range Screen-Space Bent-Normal Ambient Occlusion (replaces SSAO + SSAOBlur).
// Marches short-range horizon directions in Reverse-Z depth to compute both:
//   rgb = unoccluded average world-space bent normal in [-1, 1]
//   a   = short-range ambient occlusion visibility in [0, 1]

#include "/Engine/RenderCore/math/MathConstants.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4x4 uViewProj;
float4x4 uInvViewProj;
float4 uParams;   // x: width, y: height, z: world-space radius, w: intensity (0 disables AO)

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gBentNormalAoOut;

static const uint kDirectionCount = 8u;
static const uint kStepsPerDirection = 3u;

float hash21(uint2 p)
{
    uint h = p.x * 1664525u + p.y * 1013904223u;
    h ^= h >> 15u;
    h *= 2246822519u;
    h ^= h >> 13u;
    return float(h & 0x00FFFFFFu) / 16777216.0f;
}

float3 reconstructNormalFromDepth(uint2 pixel, float2 targetSize, float centerDepth, float3 centerPos)
{
    const uint2 maxCoord = uint2(targetSize) - 1u;
    const uint2 pxR = min(pixel + uint2(1u, 0u), maxCoord);
    const uint2 pxL = (pixel.x > 0u) ? (pixel - uint2(1u, 0u)) : pixel;
    const uint2 pxU = (pixel.y > 0u) ? (pixel - uint2(0u, 1u)) : pixel;
    const uint2 pxD = min(pixel + uint2(0u, 1u), maxCoord);

    const float dR = gSceneDepth.Load(int3(pxR, 0));
    const float dL = gSceneDepth.Load(int3(pxL, 0));
    const float dU = gSceneDepth.Load(int3(pxU, 0));
    const float dD = gSceneDepth.Load(int3(pxD, 0));

    const float3 posX = (abs(dR - centerDepth) < abs(dL - centerDepth) && dR > 0.0f)
                            ? (reconstructWorldPosition(pxR, targetSize, dR, uInvViewProj) - centerPos)
                            : (centerPos - reconstructWorldPosition(pxL, targetSize, max(dL, 1e-6f), uInvViewProj));
    const float3 posY = (abs(dD - centerDepth) < abs(dU - centerDepth) && dD > 0.0f)
                            ? (reconstructWorldPosition(pxD, targetSize, dD, uInvViewProj) - centerPos)
                            : (centerPos - reconstructWorldPosition(pxU, targetSize, max(dU, 1e-6f), uInvViewProj));

    const float3 n = cross(posY, posX);
    const float lenSq = dot(n, n);
    return (lenSq > 1e-10f) ? (n * rsqrt(lenSq)) : float3(0.0f, 1.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    const uint2 targetDims = uint2(uParams.xy);
    if (pixel.x >= targetDims.x || pixel.y >= targetDims.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0f || uParams.w <= 0.0f)
    {
        gBentNormalAoOut[pixel] = float4(0.0f, 1.0f, 0.0f, 1.0f);
        return;
    }

    const float2 targetSize = uParams.xy;
    const float3 worldPos = reconstructWorldPosition(pixel, targetSize, depth, uInvViewProj);
    const float3 N = reconstructNormalFromDepth(pixel, targetSize, depth, worldPos);

    const float3 up = (abs(N.y) < 0.95f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 T = normalize(cross(up, N));
    const float3 B = cross(N, T);

    const float baseAngle = hash21(pixel) * (2.0f * kPi);
    const float radius = max(uParams.z, 0.05f);

    float3 bentNormalAccum = N * 0.25f;
    float unoccludedSum = 0.0f;

    [unroll]
    for (uint d = 0u; d < kDirectionCount; ++d)
    {
        const float angle = baseAngle + (float(d) / float(kDirectionCount)) * (2.0f * kPi);
        const float3 tangentDir = T * cos(angle) + B * sin(angle);
        float maxHorizonCos = 0.0f;

        [unroll]
        for (uint s = 1u; s <= kStepsPerDirection; ++s)
        {
            const float stepRadius = radius * (float(s) / float(kStepsPerDirection));
            const float3 probeWorld = worldPos + tangentDir * stepRadius + N * (0.02f * stepRadius);
            const float4 clip = mul(uViewProj, float4(probeWorld, 1.0f));
            if (clip.w <= 1e-5f)
            {
                continue;
            }
            const float3 ndc = clip.xyz / clip.w;
            const float2 sampleUv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            if (any(sampleUv < 0.0f) || any(sampleUv >= 1.0f))
            {
                continue;
            }

            const uint2 samplePx = clamp(uint2(sampleUv * targetSize), uint2(0u, 0u), targetDims - 1u);
            const float sampleDepth = gSceneDepth.Load(int3(samplePx, 0));
            if (sampleDepth <= 0.0f)
            {
                continue;
            }

            const float3 samplePos = reconstructWorldPosition(samplePx, targetSize, sampleDepth, uInvViewProj);
            const float3 delta = samplePos - worldPos;
            const float distSq = dot(delta, delta);
            if (distSq > 1e-5f && distSq < radius * radius * 2.25f)
            {
                const float invDist = rsqrt(distSq);
                const float dist = distSq * invDist;
                const float falloff = saturate(1.0f - dist / (radius * 1.5f));
                const float horizonSin = saturate(dot(delta * invDist, N) - 0.08f) * falloff;
                maxHorizonCos = max(maxHorizonCos, horizonSin);
            }
        }

        const float visibility = 1.0f - maxHorizonCos;
        unoccludedSum += visibility;
        // Tilt bent normal toward unoccluded directions.
        const float3 unoccludedDir = normalize(N + tangentDir * (0.5f * visibility));
        bentNormalAccum += unoccludedDir * visibility;
    }

    const float rawAo = saturate(unoccludedSum / float(kDirectionCount));
    const float finalAo = pow(rawAo, max(uParams.w, 0.01f));
    const float3 bentNormal = normalize(bentNormalAccum);

    gBentNormalAoOut[pixel] = float4(bentNormal, finalAo);
}
