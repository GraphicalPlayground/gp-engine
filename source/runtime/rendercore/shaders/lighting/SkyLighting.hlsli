// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Sky image-based lighting: the octahedral direction mapping of the sky and the 2x2 prefiltered SkyIBL atlas.
//
// `AtmosphereSkyCapture.hlsl` bakes four octahedral quadrants into one texture, by increasing roughness:
//   quadrant 0: sharp sky radiance (background, mirror reflections)    quadrant 1: roughness ~0.35
//   quadrant 2: roughness ~0.70                                        quadrant 3: diffuse irradiance (roughness 1)
// Shading passes sample it here; the bake writes it with `octahedralDecode`, so both sides share one mapping.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"`.

#pragma once

// Roughness at which the specular lookup moves from quadrant 0->1 to quadrant 1->2, and from 1->2 to 2->3.
static const float kSkyIblRoughnessBand1 = 0.35f;
static const float kSkyIblRoughnessBand2 = 0.70f;

/// Brightness of the sky relative to the day sky, radiance `(0.25, 0.40, 0.65)`, that the ambient constants of the
/// global illumination passes were tuned under: scales them, so that what stands in for sky light fades with the sky.
float getRelativeSkyBrightness(float3 skyRadiance)
{
    return dot(skyRadiance, float3(0.2126f, 0.7152f, 0.0722f)) / 0.38616f;
}

/// Encodes a unit direction onto `[0, 1]^2` with the sky's octahedral mapping (Y up: the zenith maps to the center).
float2 octahedralEncode(float3 n)
{
    const float invL1 = 1.0f / max(abs(n.x) + abs(n.y) + abs(n.z), 0.00001f);
    float2 p = n.xz * invL1;
    if (n.y < 0.0f)
    {
        const float2 signNotZero = float2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
        p = (1.0f - abs(p.yx)) * signNotZero;
    }
    return p * 0.5f + 0.5f;
}

/// Decodes an octahedral UV in `[0, 1]^2` back to a unit direction (inverse of `octahedralEncode`).
float3 octahedralDecode(float2 uv)
{
    const float2 f = uv * 2.0f - 1.0f;
    float3 n = float3(f.x, 1.0f - abs(f.x) - abs(f.y), f.y);
    if (n.y < 0.0f)
    {
        const float2 signNotZero = float2(n.x >= 0.0f ? 1.0f : -1.0f, n.z >= 0.0f ? 1.0f : -1.0f);
        n.xz = (1.0f - abs(n.zx)) * signNotZero;
    }
    return normalize(n);
}

/// Maps a local octahedral UV into one quadrant of the 2x2 SkyIBL atlas, inset by half a texel so bilinear filtering
/// never bleeds across a quadrant edge.
float2 getIBLAtlasUV(float2 octUV, uint quadrant, float quadrantTexels)
{
    const float2 quadrantOrigin = float2(float(quadrant & 1u), float(quadrant >> 1u)) * 0.5f;
    const float pad = 0.5f / quadrantTexels;
    const float2 clamped = lerp(pad, 1.0f - pad, saturate(octUV));
    return quadrantOrigin + clamped * 0.5f;
}

/// Prefiltered sky radiance along `dir` for a surface of `roughness`, blending linearly between the two quadrants
/// whose roughness bands bracket it.
float3 samplePrefilteredIBL(
    Texture2D<float4> skyIbl, SamplerState linearClampSampler, float quadrantTexels, float3 dir, float roughness
)
{
    const float2 octUV = octahedralEncode(dir);
    uint lowerQuadrant = 2u;
    float t = saturate((roughness - kSkyIblRoughnessBand2) / (1.0f - kSkyIblRoughnessBand2));
    if (roughness <= kSkyIblRoughnessBand1)
    {
        lowerQuadrant = 0u;
        t = saturate(roughness / kSkyIblRoughnessBand1);
    }
    else if (roughness <= kSkyIblRoughnessBand2)
    {
        lowerQuadrant = 1u;
        t = saturate((roughness - kSkyIblRoughnessBand1) / (kSkyIblRoughnessBand2 - kSkyIblRoughnessBand1));
    }
    const float2 lowerUV = getIBLAtlasUV(octUV, lowerQuadrant, quadrantTexels);
    const float2 upperUV = getIBLAtlasUV(octUV, lowerQuadrant + 1u, quadrantTexels);
    const float3 lower = skyIbl.SampleLevel(linearClampSampler, lowerUV, 0.0f).rgb;
    const float3 upper = skyIbl.SampleLevel(linearClampSampler, upperUV, 0.0f).rgb;
    return lerp(lower, upper, t);
}
