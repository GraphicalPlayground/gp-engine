// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_REFLECTION_COMMON_HLSLI
#define GP_GI_REFLECTION_COMMON_HLSLI

#include "/Engine/RenderCore/math/MathConstants.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"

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

/// @brief Samples a world-space reflection direction of the slab's top lobe: its coat, else its (stretched) base.
/// @param T Tangent the base is stretched along; zero for none.
float3 sampleReflectionLobe(MaterialSlab slab, float3 N, float3 T, float3 V, float2 u)
{
    if (getReflectionLobeRoughness(slab) <= 0.03f)
    {
        return reflect(-V, N);
    }
    const float3 up = (abs(N.y) < 0.95f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    T -= N * dot(N, T);
    T = normalize((dot(T, T) > 1e-6f) ? T : cross(up, N));
    const float3 B = cross(N, T);
    const bool isCoated = slab.clearCoat > 0.0f;
    const float roughness = isCoated ? slab.clearCoatRoughness : slab.roughness;
    const float alpha = roughness * roughness;
    const float anisotropy = isCoated ? 0.0f : slab.anisotropy;
    const float3 viewTbn = float3(dot(V, T), dot(V, B), max(dot(V, N), 1e-4f));
    const float3 H = sampleGGXVisibleNormal(
        viewTbn, max(alpha * (1.0f + anisotropy), kMinGgxAlpha), max(alpha * (1.0f - anisotropy), kMinGgxAlpha), u
    );
    return normalize(reflect(-V, T * H.x + B * H.y + N * H.z));
}

#endif   // GP_GI_REFLECTION_COMMON_HLSLI
