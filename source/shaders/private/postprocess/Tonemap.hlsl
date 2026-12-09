// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Tonemap: composites additive bloom, applies GPU auto-exposure (when enabled) + manual exposure bias, maps HDR into
// display LDR via ACES filmic curve, and sRGB-encodes when writing a non-sRGB UNorm target.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

float4 uParams;       // xy: source pixels per target pixel, z: manual exposure bias, w: 1 to sRGB-encode.
float4 uPostParams;   // x: bloom intensity, y: 1 to apply auto-exposure, z: inv output width, w: inv output height.

[[vk::binding(1)]] Texture2D<float4> gSceneColorHDR;
[[vk::binding(2)]] Texture2D<float4> gBloom;
[[vk::binding(3)]] SamplerState gLinearClampSampler;
[[vk::binding(4)]] StructuredBuffer<float> gExposure;

float4 mainVS(uint vertexId : SV_VertexID) : SV_Position
{
    // (0,0) (2,0) (0,2) in UV space: one triangle covering the whole viewport, no diagonal seam.
    const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(uv * 2.0f - 1.0f, 0.0f, 1.0f);
}

float4 mainPS(float4 position : SV_Position) : SV_Target0
{
    const int2 sourcePixel = int2(position.xy * uParams.xy);
    const float2 uv = position.xy * uPostParams.zw;

    float3 hdr = gSceneColorHDR.Load(int3(sourcePixel, 0)).rgb;
    if (uPostParams.x > 0.0f)
    {
        hdr += gBloom.SampleLevel(gLinearClampSampler, uv, 0.0f).rgb * uPostParams.x;
    }

    const float autoExposure = (uPostParams.y > 0.5f) ? gExposure[1] : 1.0f;
    const float3 ldr = tonemapACES(hdr * uParams.z * autoExposure);
    return float4(uParams.w > 0.5f ? encodeSRGB(ldr) : ldr, 1.0f);
}
