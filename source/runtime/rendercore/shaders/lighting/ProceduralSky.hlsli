// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Procedural sky radiance: `AtmosphereSkyCapture.hlsl` bakes it into the atlas the raster passes read, and the path tracer evaluates
// it per ray.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/lighting/ProceduralSky.hlsli"`.

#pragma once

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
