// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_SCREEN_PROBE_COMMON_HLSLI
#define GP_SCREEN_PROBE_COMMON_HLSLI

#include "/Engine/RenderCore/math/MathConstants.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

#define GP_SCREEN_PROBE_SPACING 16u
#define GP_SCREEN_PROBE_OCT_RES 8u

/// @brief GPU-visible placement record for one screen probe (mirrors `ScreenProbeHeaderGpu`, 32 bytes).
struct ScreenProbeHeaderGpu
{
    float4 worldPosAndDepth;       ///< xyz = world position, w = Reverse-Z depth (0 = invalid).
    float4 normalAndPackedCoord;   ///< xyz = unit world normal, w = asfloat(px | (py << 16)).
};

/// @brief Decodes a normalized octahedral coordinate `octUv` in `[0, 1]^2` into a unit 3D direction.
float3 screenProbeOctDecode(float2 octUv)
{
    float2 f = octUv * 2.0f - 1.0f;
    float3 n = float3(f.x, f.y, 1.0f - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.x += (n.x >= 0.0f) ? -t : t;
    n.y += (n.y >= 0.0f) ? -t : t;
    return normalize(n);
}

/// @brief Encodes a unit 3D direction `dir` into normalized octahedral coordinates in `[0, 1]^2`.
float2 screenProbeOctEncode(float3 dir)
{
    float l1 = abs(dir.x) + abs(dir.y) + abs(dir.z);
    float2 p = dir.xy / max(l1, 1e-6f);
    if (dir.z < 0.0f)
    {
        float2 s = float2((p.x >= 0.0f) ? 1.0f : -1.0f, (p.y >= 0.0f) ? 1.0f : -1.0f);
        p = (1.0f - abs(p.yx)) * s;
    }
    return p * 0.5f + 0.5f;
}

/// @brief Computes a deterministic per-pixel / per-probe hash in `[0, 1)`.
float screenProbeHash(uint3 p)
{
    uint h = p.x * 1664525u + p.y * 1013904223u + p.z * 2246822519u;
    h ^= h >> 15u;
    h *= 2246822519u;
    h ^= h >> 13u;
    h *= 3266489917u;
    h ^= h >> 16u;
    return float(h & 0x00FFFFFFu) / 16777216.0f;
}

/// @brief Computes bilateral plane-distance and normal similarity weight between two surface samples.
float computeProbeBilateralWeight(
    float3 posA, float3 normalA, float3 posB, float3 normalB, float planeTolerance, float normalMinDot
)
{
    float normalDot = dot(normalA, normalB);
    if (normalDot < normalMinDot)
    {
        return 0.0f;
    }
    float planeDist = abs(dot(posB - posA, normalA));
    float planeWeight = exp(-planeDist / max(planeTolerance, 1e-3f));
    float normalWeight = pow(saturate(normalDot), 4.0f);
    return planeWeight * normalWeight;
}

/// @brief Computes the combined BRDF x lighting importance-sampling PDF for a probe octahedral texel.
float computeBrdfLightingPdf(float3 rayDir, float3 surfaceNormal, float3 prevRadiance)
{
    float brdfWeight = max(dot(surfaceNormal, rayDir), 0.02f) / kPi;
    float lum = dot(max(prevRadiance, 0.0f), float3(0.2126f, 0.7152f, 0.0722f));
    float lightingWeight = 0.25f + lum;
    return max(brdfWeight * lightingWeight, 1e-4f);
}

#endif   // GP_SCREEN_PROBE_COMMON_HLSLI
