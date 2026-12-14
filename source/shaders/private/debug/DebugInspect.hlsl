// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Live RDG texture inspector pixel shader (paired with `Tonemap.hlsl:mainVS`).
// Renders any 2D RDG texture selected in the Render Graph panel with format-aware visualization.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uParams;   // xy: inverse output dimensions, z: display mode (0=UNorm, 1=HDR, 2=Depth/HZB, 3=R8, 4=Velocity), w: 1 to sRGB-encode.

[[vk::binding(1)]] Texture2D<float4> gInspectTexture;
[[vk::binding(2)]] SamplerState gPointClampSampler;

float4 mainPS(float4 position : SV_Position) : SV_Target0
{
    const float2 uv = position.xy * uParams.xy;
    const float4 tex = gInspectTexture.SampleLevel(gPointClampSampler, uv, 0.0f);
    const uint mode = uint(uParams.z + 0.5f);

    float3 rgb = tex.rgb;
    if (mode == 1u)
    {
        rgb = tonemapACES(max(tex.rgb, 0.0f));
    }
    else if (mode == 2u)
    {
        // Reverse-Z depth (`1.0` near, `0.0` far): gamma-lift so distant geometry stays legible while sky stays black.
        const float d = saturate(tex.r);
        const float v = pow(d, 0.25f);
        rgb = float3(v, v, v);
    }
    else if (mode == 3u)
    {
        rgb = tex.rrr;
    }
    else if (mode == 4u)
    {
        const float2 vel = tex.rg;
        rgb = saturate(float3(abs(vel.x) * 48.0f, abs(vel.y) * 48.0f, length(vel) * 24.0f));
    }
    else
    {
        rgb = saturate(tex.rgb);
    }

    return float4(uParams.w > 0.5f ? encodeSRGB(rgb) : rgb, 1.0f);
}
