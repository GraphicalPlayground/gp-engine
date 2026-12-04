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

// Binding 2: `$Globals` (0) and `gSceneMaterials` (1) own the lower slots of the vertex stage, which sees this too.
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
    const SceneMaterial material = gSceneMaterials[input.drawIndex];
    // Reads `Position` and `UV0` only: no tangent frame fetch for a motion vector.
    const uint4 streams = gInstanceData[input.drawIndex].vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + input.vertexId);
    VSOutput output;
    // Same expression as `SceneGeometry.hlsli`, so the `Equal` depth test matches the pre-pass bit for bit.
    precise const float4 worldPosition = float4(transformPoint(gWorldFromLocal[input.drawIndex], position), 1.0f);
    output.position = mul(uJitteredViewProj, worldPosition);
    output.currClip = mul(uCurrUnjitteredViewProj, worldPosition);
    const float3 prevWorldPosition = transformPoint(gPrevWorldFromLocal[input.drawIndex], position);
    output.prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPosition, 1.0f));
    output.uv = loadVertexUV(gVertexUV0, streams.z + input.vertexId, material.uv0ScaleBias);
    output.alphaParams = float2(material.baseColorFactor.a, material.materialParams.z);
    output.baseColorTexture = material.textures.x;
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
