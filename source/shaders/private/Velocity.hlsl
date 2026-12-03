// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Screen-space velocity pass: writes per-pixel UV motion vectors (`currUnjitteredUV - prevUnjitteredUV`) for all
// visible opaque geometry (depth test `Equal` against `SceneDepth`).

#include "DeferredCommon.hlsli"

float4x4 uJitteredMVP;
float4x4 uCurrUnjitteredMVP;
float4x4 uPrevUnjitteredMVP;
float4 uAlphaParams;   // x: baseColor alpha factor, y: alpha cutoff, zw: unused.

struct VSInput
{
    float3 inPosition : POSITION;
    float3 inNormal   : NORMAL;
    float2 inUV       : TEXCOORD0;
    float4 inTangent  : TANGENT;
};

struct VSOutput
{
    float4 position                         : SV_Position;
    float4 currClip                         : TEXCOORD0;
    float4 prevClip                         : TEXCOORD1;
    float2 uv                               : TEXCOORD2;
    nointerpolation float2 alphaParams      : TEXCOORD3;
};

VSOutput mainVS(VSInput input)
{
    VSOutput output;
    const float4 localPos = float4(input.inPosition, 1.0f);
    output.position = mul(uJitteredMVP, localPos);
    output.currClip = mul(uCurrUnjitteredMVP, localPos);
    output.prevClip = mul(uPrevUnjitteredMVP, localPos);
    output.uv = input.inUV;
    output.alphaParams = uAlphaParams.xy;
    return output;
}

[[vk::binding(0)]] Texture2D gBaseColorTexture;
[[vk::binding(1)]] SamplerState gMaterialSampler;

float2 mainPS(VSOutput input) : SV_Target0
{
    if (input.alphaParams.y > 0.0f)
    {
        const float alpha = gBaseColorTexture.Sample(gMaterialSampler, input.uv).a * input.alphaParams.x;
        clip(alpha - input.alphaParams.y);
    }

    const float2 currNDC = input.currClip.xy / max(abs(input.currClip.w), 0.00001f);
    const float2 prevNDC = input.prevClip.xy / max(abs(input.prevClip.w), 0.00001f);
    return ndcToUV(currNDC) - ndcToUV(prevNDC);
}
