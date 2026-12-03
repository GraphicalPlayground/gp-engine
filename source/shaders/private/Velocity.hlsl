// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Screen-space velocity pass: writes per-pixel UV motion vectors (`currUnjitteredUV - prevUnjitteredUV`) for all
// visible opaque geometry (depth test `Equal` against `SceneDepth`).

#include "DeferredCommon.hlsli"
#include "SceneDrawData.hlsli"

float4x4 uJitteredViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;

// Binding 2: `$Globals` (0) and `gDrawData` (1) own the lower slots of the vertex stage, which sees this too.
[[vk::binding(2)]] SamplerState gMaterialSampler;

struct VSOutput
{
    float4 position                         : SV_Position;
    float4 currClip                         : TEXCOORD0;
    float4 prevClip                         : TEXCOORD1;
    float2 uv                               : TEXCOORD2;
    nointerpolation float2 alphaParams      : TEXCOORD3;
    nointerpolation uint baseColorTexture   : TEXCOORD4;
};

VSOutput mainVS(VSInput input)
{
    const DrawData draw = gDrawData[input.drawIndex];
    VSOutput output;
    // Same expression as `SceneGeometry.hlsli`, so the `Equal` depth test matches the pre-pass bit for bit.
    precise const float4 worldPosition = mul(draw.model, float4(input.inPosition, 1.0f));
    output.position = mul(uJitteredViewProj, worldPosition);
    output.currClip = mul(uCurrUnjitteredViewProj, worldPosition);
    output.prevClip = mul(uPrevUnjitteredViewProj, mul(draw.prevModel, float4(input.inPosition, 1.0f)));
    output.uv = input.inUV;
    output.alphaParams = float2(draw.baseColorFactor.a, draw.materialParams.z);
    output.baseColorTexture = draw.textures.x;
    return output;
}

float2 mainPS(VSOutput input) : SV_Target0
{
    if (input.alphaParams.y > 0.0f)
    {
        const float alpha = sampleBindless(input.baseColorTexture, gMaterialSampler, input.uv).a * input.alphaParams.x;
        clip(alpha - input.alphaParams.y);
    }

    const float2 currNDC = input.currClip.xy / max(abs(input.currClip.w), 0.00001f);
    const float2 prevNDC = input.prevClip.xy / max(abs(input.prevClip.w), 0.00001f);
    return ndcToUV(currNDC) - ndcToUV(prevNDC);
}
