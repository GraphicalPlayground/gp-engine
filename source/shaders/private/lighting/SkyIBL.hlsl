// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Procedural atmospheric sky & prefiltered image-based lighting (IBL) atlas (async compute).
// Generates a 256x256 RGBA16F texture partitioned into four 128x128 octahedral quadrants:
//   Quadrant 0 (top-left)    : Roughness 0.00 (sharp sky + sun disk + horizon + ground bounce)
//   Quadrant 1 (top-right)   : Roughness 0.35 (GGX-prefiltered specular environment)
//   Quadrant 2 (bottom-left) : Roughness 0.70 (GGX-prefiltered specular environment)
//   Quadrant 3 (bottom-right): Diffuse cosine-weighted irradiance

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uSunDirection;   // xyz: normalized direction toward sun, w: sun illuminance.
float4 uSkyParams;      // x: ambient intensity, y: quadrant texels (128), zw: unused.

[[vk::binding(1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSkyIBL;

// Evaluates a smooth procedural atmospheric sky dome (zenith-to-horizon Rayleigh gradient, Mie sun glow, soft ground
// haze) with no hard horizon cut.
float3 evaluateProceduralSky(float3 dir, float3 sunDir, float sunIntensity, bool includeSunDisk)
{
    const float up = dir.y;
    const float3 zenithColor = float3(0.08f, 0.17f, 0.36f);
    const float3 horizonColor = float3(0.26f, 0.35f, 0.48f);
    const float3 groundColor = float3(0.06f, 0.065f, 0.075f);

    const float horizonFactor = pow(1.0f - saturate(up), 2.8f);
    float3 sky = lerp(zenithColor, horizonColor, horizonFactor);

    // Subtle warm scattering around the sun (Mie phase approximation).
    const float cosTheta = saturate(dot(dir, sunDir));
    const float sunHalo = pow(cosTheta, 8.0f) * 0.20f + pow(cosTheta, 64.0f) * 0.40f;
    const float3 sunTint = float3(1.0f, 0.92f, 0.78f);
    sky += sunTint * sunHalo * (0.18f + 0.10f * sunIntensity) * smoothstep(-0.15f, 0.15f, up);

    if (includeSunDisk)
    {
        const float sunDisk = smoothstep(0.9992f, 0.9998f, dot(dir, sunDir));
        sky += sunTint * sunDisk * max(sunIntensity * 1.8f, 0.8f);
    }

    // Wide, smooth atmospheric haze transition below the horizon.
    const float groundBlend = smoothstep(-0.25f, 0.18f, up);
    const float3 litGround = groundColor * (0.65f + 0.25f * saturate(sunDir.y) * max(sunIntensity, 0.5f));
    return lerp(litGround, sky, groundBlend);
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
    const uint quadSize = uint(uSkyParams.y);
    const uint atlasSize = quadSize * 2u;
    if (any(dispatchId.xy >= uint2(atlasSize, atlasSize)))
    {
        return;
    }

    const uint qx = dispatchId.x / quadSize;
    const uint qy = dispatchId.y / quadSize;
    const uint quadrant = (qy << 1u) | qx;
    const float2 localUV = (float2(dispatchId.xy % quadSize) + 0.5f) / float(quadSize);
    const float3 dir = octahedralDecode(localUV);
    const float3 sunDir = normalize(uSunDirection.xyz);
    const float sunIntensity = uSunDirection.w;

    float3 result = float3(0.0f, 0.0f, 0.0f);
    if (quadrant == 0u)
    {
        // Sharp sky + sun disk (used for both mirror reflections and the sky background).
        result = evaluateProceduralSky(dir, sunDir, sunIntensity, true);
    }
    else if (quadrant == 3u)
    {
        // Cosine-weighted diffuse irradiance integral over the hemisphere.
        static const uint kDiffuseSamples = 64u;
        for (uint i = 0u; i < kDiffuseSamples; ++i)
        {
            const float3 sampleDir = importanceSampleCosineHemisphere(hammersley(i, kDiffuseSamples), dir);
            result += evaluateProceduralSky(sampleDir, sunDir, sunIntensity, false);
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
                result += evaluateProceduralSky(L, sunDir, sunIntensity, false) * NoL;
                totalWeight += NoL;
            }
        }
        result /= max(totalWeight, 0.0001f);
    }

    gSkyIBL[dispatchId.xy] = float4(result, 1.0f);
}
