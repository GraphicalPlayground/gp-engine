// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Cascaded shadow map sampling of the sun, shared by every pass that shades or visualizes a lit surface.
//
// The four cascade depth maps are Reverse-Z (`1` near, `0` far) and stay separate `Texture2D`s, so a pass passes all
// four and the cascade index picks one; the matching view-projections and splits arrive in one `CascadeShadowParams`
// that a pass declares in its `$Globals` (`CascadeShadowParams uCascadeShadow;`).
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/lighting/ShadowSampling.hlsli"`.

#pragma once

#include "/Engine/RenderCore/scene/ScreenSpace.hlsli"

// Directional shadow cascades rendered per frame (mirrors `kShadowCascadeCount` in the renderer).
#define GP_SHADOW_CASCADE_COUNT 4

// Fraction of the last cascade's far distance where shadows start fading to fully lit.
static const float kShadowFadeStartFraction = 0.88f;

// Extra normal bias per cascade index: coarser cascades cover more world per texel and need more offset.
static const float kShadowNormalBiasPerCascade = 0.75f;

/// Cascaded shadow parameters as a pass uploads them (`$Globals` layout: 4 matrices, then two `float4`s).
struct CascadeShadowParams
{
    float4x4 viewProj[GP_SHADOW_CASCADE_COUNT];   // World to light clip space, one per cascade.
    float4 splits;                                 // World-space far distance of cascades 0..3 from the camera.
    float4 params;   // x: shadow map texel size (`1 / size`, `<= 0` disables shadows), y: normal bias,
                     // z: depth bias, w: free for the owning pass (deferred shading stores the IBL quadrant texels).
};

/// Returns the tightest cascade whose far split lies beyond `cameraDist` (the last cascade past every split).
uint selectShadowCascade(float4 splits, float cameraDist)
{
    if (cameraDist < splits.x)
    {
        return 0u;
    }
    if (cameraDist < splits.y)
    {
        return 1u;
    }
    if (cameraDist < splits.z)
    {
        return 2u;
    }
    return 3u;
}

/// Returns the blend toward fully lit near the far shadow distance: 0 before the fade starts, 1 at `splits.w`.
float computeShadowFade(float4 splits, float cameraDist)
{
    const float fadeStart = splits.w * kShadowFadeStartFraction;
    return saturate((cameraDist - fadeStart) / max(splits.w - fadeStart, 0.001f));
}

/// Loads one Reverse-Z depth texel of cascade `cascadeIndex`.
float loadShadowCascadeDepth(
    Texture2D<float> cascade0,
    Texture2D<float> cascade1,
    Texture2D<float> cascade2,
    Texture2D<float> cascade3,
    uint cascadeIndex,
    int2 coord
)
{
    if (cascadeIndex == 0u)
    {
        return cascade0.Load(int3(coord, 0));
    }
    if (cascadeIndex == 1u)
    {
        return cascade1.Load(int3(coord, 0));
    }
    if (cascadeIndex == 2u)
    {
        return cascade2.Load(int3(coord, 0));
    }
    return cascade3.Load(int3(coord, 0));
}

/// 3x3 PCF visibility of `worldPos` in one cascade: 1 fully lit, 0 fully shadowed. Points outside the cascade's
/// light frustum are lit.
float sampleShadowCascade(
    Texture2D<float> cascade0,
    Texture2D<float> cascade1,
    Texture2D<float> cascade2,
    Texture2D<float> cascade3,
    CascadeShadowParams shadow,
    uint cascadeIndex,
    float3 worldPos,
    float3 N
)
{
    const float normalBias = shadow.params.y * (1.0f + float(cascadeIndex) * kShadowNormalBiasPerCascade);
    const float4 lightClip = mul(shadow.viewProj[cascadeIndex], float4(worldPos + N * normalBias, 1.0f));
    if (lightClip.w <= 0.00001f)
    {
        return 1.0f;
    }

    const float3 ndc = lightClip.xyz / lightClip.w;
    const float2 uv = ndcToUV(ndc.xy);
    if (any(uv <= 0.001f) || any(uv >= 0.999f) || ndc.z <= 0.0f || ndc.z >= 1.0f)
    {
        return 1.0f;
    }

    const int mapSize = max(int(round(1.0f / max(shadow.params.x, 0.0001f))), 1);
    const int2 centerTexel = clamp(int2(uv * float(mapSize)), int2(0, 0), int2(mapSize - 1, mapSize - 1));
    const float compareDepth = ndc.z + shadow.params.z;

    float lit = 0.0f;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 tap = clamp(centerTexel + int2(dx, dy), int2(0, 0), int2(mapSize - 1, mapSize - 1));
            const float shadowDepth = loadShadowCascadeDepth(cascade0, cascade1, cascade2, cascade3, cascadeIndex, tap);
            // Reverse-Z: the receiver is lit when it is at least as near as the stored occluder.
            lit += (compareDepth >= shadowDepth) ? 1.0f : 0.0f;
        }
    }
    return lit * (1.0f / 9.0f);
}

/// Sun visibility of `worldPos` at `cameraDist` from the camera: picks the cascade, filters it, and fades to lit at
/// the far shadow distance. Returns 1 when shadows are disabled or the point lies past the last cascade.
float evaluateCascadedShadow(
    Texture2D<float> cascade0,
    Texture2D<float> cascade1,
    Texture2D<float> cascade2,
    Texture2D<float> cascade3,
    CascadeShadowParams shadow,
    float3 worldPos,
    float3 N,
    float cameraDist
)
{
    if (cameraDist >= shadow.splits.w || shadow.params.x <= 0.0f)
    {
        return 1.0f;
    }

    const uint cascadeIndex = selectShadowCascade(shadow.splits, cameraDist);
    const float visibility =
        sampleShadowCascade(cascade0, cascade1, cascade2, cascade3, shadow, cascadeIndex, worldPos, N);
    return lerp(visibility, 1.0f, computeShadowFade(shadow.splits, cameraDist));
}
