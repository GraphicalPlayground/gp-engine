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

/// @brief Returns the pixel a uniform probe sits on in the given frame, jittered inside its 16x16 tile.
uint2 getScreenProbePixel(uint2 probeCoord, uint frameIndex, uint2 screenSize)
{
    const uint jitterX = ((frameIndex * 5u + probeCoord.x * 3u) & 7u) + 4u;
    const uint jitterY = ((frameIndex * 7u + probeCoord.y * 5u) & 7u) + 4u;
    return min(probeCoord * GP_SCREEN_PROBE_SPACING + uint2(jitterX, jitterY), screenSize - 1u);
}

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

/// Share of a surface's light that comes from around `direction`, per area of the octahedral map. Equal areas of the map
/// do not cover equal solid angles: a point of the octahedron at distance r covers 1 / r^3.
float getScreenProbeCosineWeight(float3 direction, float3 surfaceNormal)
{
    const float l1 = abs(direction.x) + abs(direction.y) + abs(direction.z);
    return saturate(dot(surfaceNormal, direction)) * l1 * l1 * l1;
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

#endif   // GP_SCREEN_PROBE_COMMON_HLSLI
