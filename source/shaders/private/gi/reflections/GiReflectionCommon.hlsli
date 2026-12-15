// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_REFLECTION_COMMON_HLSLI
#define GP_GI_REFLECTION_COMMON_HLSLI

#include "/Engine/RenderCore/math/MathConstants.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

/// @brief Deterministic blue-noise-like hash in `[0, 1)`.
float reflHash(uint3 p)
{
    uint h = p.x * 1664525u + p.y * 1013904223u + p.z * 2246822519u;
    h ^= h >> 15u;
    h *= 2246822519u;
    h ^= h >> 13u;
    h *= 3266489917u;
    h ^= h >> 16u;
    return float(h & 0x00FFFFFFu) / 16777216.0f;
}

/// @brief Samples a GGX half-vector in tangent space using VNDF importance sampling (Heitz 2018).
float3 sampleGgxVndfTangent(float3 Ve, float alpha, float2 u)
{
    const float3 Vh = normalize(float3(alpha * Ve.x, alpha * Ve.y, Ve.z));
    const float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
    const float3 T1 = (lensq > 0.0f) ? (float3(-Vh.y, Vh.x, 0.0f) * rsqrt(lensq)) : float3(1.0f, 0.0f, 0.0f);
    const float3 T2 = cross(Vh, T1);

    const float r = sqrt(saturate(u.x));
    const float phi = 2.0f * kPi * u.y;
    float t1 = r * cos(phi);
    float t2 = r * sin(phi);
    const float s = 0.5f * (1.0f + Vh.z);
    t2 = (1.0f - s) * sqrt(max(1.0f - t1 * t1, 0.0f)) + s * t2;

    const float3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0f, 1.0f - t1 * t1 - t2 * t2)) * Vh;
    return normalize(float3(alpha * Nh.x, alpha * Nh.y, max(0.0f, Nh.z)));
}

/// @brief Samples a world-space glossy reflection direction around `N` for view vector `V`.
float3 sampleGgxReflectionDir(float3 N, float3 V, float roughness, float2 u)
{
    if (roughness <= 0.03f)
    {
        return reflect(-V, N);
    }
    const float alpha = max(roughness * roughness, 0.001f);
    const float3 up = (abs(N.y) < 0.95f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 T = normalize(cross(up, N));
    const float3 B = cross(N, T);
    const float3 Ve = float3(dot(V, T), dot(V, B), max(dot(V, N), 1e-4f));
    const float3 Hts = sampleGgxVndfTangent(Ve, alpha, u);
    const float3 H = normalize(T * Hts.x + B * Hts.y + N * Hts.z);
    return normalize(reflect(-V, H));
}

#endif   // GP_GI_REFLECTION_COMMON_HLSLI
