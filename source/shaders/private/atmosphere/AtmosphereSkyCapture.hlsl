// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Sky capture: the sky as image-based light, a 256x256 atlas of four 128x128 octahedral quadrants (async compute).
//   Quadrant 0 (top-left)    : Roughness 0.00 (sharp sky and ground)
//   Quadrant 1 (top-right)   : Roughness 0.35 (GGX-prefiltered specular environment)
//   Quadrant 2 (bottom-left) : Roughness 0.70 (GGX-prefiltered specular environment)
//   Quadrant 3 (bottom-right): Diffuse cosine-weighted irradiance
// One dispatch fills one or more whole quadrants, so the capture can be spread over frames: quadrant 0 freezes the sky,
// and the others filter that copy, not a sky that has moved on since.
// The physical sky holds no sun disk here: surfaces already get the sun as a light. The procedural sky keeps its own.

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"
#include "/Engine/RenderCore/lighting/ProceduralSky.hlsli"
#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

AtmosphereViewParams uAtmosphere;
float4 uSunDirection;   // Procedural sky. xyz: unit direction toward the sun, w: sun illuminance.
uint4 uCapture;         // x: first quadrant, y: quadrant texels (128), zw: unused.

[[vk::binding(1)]] Texture2D<float4> gSkyView;
[[vk::binding(2)]] SamplerState gLinearClampSampler;
[[vk::binding(3)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSkyIBL;

/// Sky along `dir` as the filtered quadrants see it.
float3 loadCapturedSky(float3 dir)
{
    if (uAtmosphere.isEnabled == 0u)
    {
        return evaluateProceduralSky(dir, uSunDirection.xyz, uSunDirection.w, false);
    }
    const uint2 texel = min(uint2(octahedralEncode(dir) * float(uCapture.y)), uCapture.y - 1u);
    return gSkyIBL[texel].rgb;
}

// Hammersley low-discrepancy sequence on [0, 1)^2.
float2 hammersley(uint i, uint n)
{
    uint bits = (i << 16u) | (i >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float2(float(i) / float(n), float(bits) * 2.3283064365386963e-10f);
}

void buildOrthonormalBasis(float3 N, out float3 T, out float3 B)
{
    const float3 up = (abs(N.y) < 0.999f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    T = normalize(cross(up, N));
    B = cross(N, T);
}

float3 importanceSampleGGX(float2 xi, float3 N, float roughness)
{
    const float a = roughness * roughness;
    const float phi = 2.0f * kPi * xi.x;
    const float cosTheta = sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
    const float sinTheta = sqrt(saturate(1.0f - cosTheta * cosTheta));

    float3 T;
    float3 B;
    buildOrthonormalBasis(N, T, B);
    return normalize(T * (cosTheta * 0.0f + sinTheta * cos(phi)) + B * (sinTheta * sin(phi)) + N * cosTheta);
}

float3 importanceSampleCosineHemisphere(float2 xi, float3 N)
{
    const float phi = 2.0f * kPi * xi.x;
    const float cosTheta = sqrt(1.0f - xi.y);
    const float sinTheta = sqrt(xi.y);

    float3 T;
    float3 B;
    buildOrthonormalBasis(N, T, B);
    return normalize(T * (sinTheta * cos(phi)) + B * (sinTheta * sin(phi)) + N * cosTheta);
}

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    // One group layer per quadrant.
    const uint quadSize = uCapture.y;
    const uint quadrant = uCapture.x + dispatchId.z;
    const float2 localUV = (float2(dispatchId.xy) + 0.5f) / float(quadSize);
    const float3 dir = octahedralDecode(localUV);

    float3 result = float3(0.0f, 0.0f, 0.0f);
    if (quadrant == 0u)
    {
        result = (uAtmosphere.isEnabled != 0u)
                     ? sampleAtmosphereSky(gSkyView, gLinearClampSampler, uAtmosphere, dir)
                     : evaluateProceduralSky(dir, uSunDirection.xyz, uSunDirection.w, true);
    }
    else if (quadrant == 3u)
    {
        // Cosine-weighted diffuse irradiance integral over the hemisphere.
        static const uint kDiffuseSamples = 64u;
        for (uint i = 0u; i < kDiffuseSamples; ++i)
        {
            const float3 sampleDir = importanceSampleCosineHemisphere(hammersley(i, kDiffuseSamples), dir);
            result += loadCapturedSky(sampleDir);
        }
        result /= float(kDiffuseSamples);
    }
    else
    {
        // GGX importance-sampled prefiltered specular radiance.
        const float roughness = (quadrant == 1u) ? kSkyIblRoughnessBand1 : kSkyIblRoughnessBand2;
        static const uint kSpecularSamples = 32u;
        float totalWeight = 0.0f;
        for (uint i = 0u; i < kSpecularSamples; ++i)
        {
            const float3 H = importanceSampleGGX(hammersley(i, kSpecularSamples), dir, roughness);
            const float3 L = normalize(2.0f * dot(dir, H) * H - dir);
            const float NoL = saturate(dot(dir, L));
            if (NoL > 0.0f)
            {
                result += loadCapturedSky(L) * NoL;
                totalWeight += NoL;
            }
        }
        result /= max(totalWeight, 0.0001f);
    }

    gSkyIBL[uint2(quadrant & 1u, quadrant >> 1u) * quadSize + dispatchId.xy] = float4(result, 1.0f);
}
