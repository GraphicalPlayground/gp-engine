// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Screen-space velocity pass: writes per-pixel UV motion vectors (`currUnjitteredUV - prevUnjitteredUV`) for all
// visible opaque geometry (depth test `Equal` against `SceneDepth`).

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/scene/SceneDrawData.hlsli"

float4x4 uJitteredViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;
uint4 uSceneParams;   // x: GPU Scene frame (`GpuScene::getFrameIndex`), compared to each payload's lastUpdateFrame.

// Binding 2: pixel stage resource index 1 (right after `gMaterialTable` at binding 1 / index 0).
[[vk::binding(2)]] SamplerState gMaterialSampler;

struct VSOutput
{
    float4 position                    : SV_Position;
    float4 currClip                    : TEXCOORD0;
    float4 prevClip                    : TEXCOORD1;
    float2 uv                          : TEXCOORD2;
    nointerpolation uint materialIndex : TEXCOORD3;
};

VSOutput mainVS(VSInput input)
{
    const SceneInstanceData instance = gInstanceData[input.drawIndex];
    // Reads `Position` and `UV0` only: no tangent frame fetch for a motion vector.
    const uint4 streams = instance.vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + input.vertexId);
    VSOutput output;
    // Same expression as `SceneGeometry.hlsli`, so the `Equal` depth test matches the pre-pass bit for bit.
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[input.drawIndex];
    precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
    output.position = mul(uJitteredViewProj, worldPosition);
    output.currClip = mul(uCurrUnjitteredViewProj, worldPosition);
    const PackedTransform3x4 prevWorldFromLocal =
        loadInstancePrevTransform(gInstancePayload, instance.payloadHeader, worldFromLocal, uSceneParams.x);
    const float3 prevPosition = loadInstancePrevLocalPosition(
        gInstancePayload, instance.payloadHeader, gVertexPositions, streams.x + input.vertexId, position
    );
    const float3 prevWorldPosition = transformPoint(prevWorldFromLocal, prevPosition);
    output.prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPosition, 1.0f));
    output.uv = loadVertexUV(gVertexUV0, streams.z + input.vertexId, instance.uv0ScaleBias);
    output.materialIndex = instance.materialIndex;
    return output;
}

float2 mainPS(VSOutput input) : SV_Target0
{
    const GpuMaterial material = gMaterialTable[input.materialIndex];
    if (material.materialParams.z > 0.0f)
    {
        const float alpha = sampleBindless(material.textures0.x, gMaterialSampler, input.uv).a * material.baseColorFactor.a;
        clip(alpha - material.materialParams.z);
    }

    const float2 currNDC = input.currClip.xy / max(abs(input.currClip.w), 0.00001f);
    const float2 prevNDC = input.prevClip.xy / max(abs(input.prevClip.w), 0.00001f);
    return ndcToUV(currNDC) - ndcToUV(prevNDC);
}
