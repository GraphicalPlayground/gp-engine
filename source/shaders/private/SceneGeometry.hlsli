// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Vertex stage shared by shadow cascades, the depth pre-pass, and the G-buffer pass. `$Globals` holds only the pass
// view-projection (`SceneViewGlobals` in `GeometryPasses.cpp`, `-Zpc`); everything per draw comes from the GPU Scene, and
// every vertex attribute is pulled from the split streams (`SceneDrawData.hlsli`).
// Material constants and heap slots ride to the pixel stage in flat interpolants, so the pixel stages own no globals
// and only bind the material sampler.

#pragma once

#include "SceneDrawData.hlsli"

float4x4 uViewProj;

// Binding 2: `$Globals` (0) and `gSceneMaterials` (1) own the lower slots of the vertex stage, which sees this too.
[[vk::binding(2)]] SamplerState gMaterialSampler;

struct VSOutput
{
    float4 position                             : SV_Position;
    float3 worldNormal                          : TEXCOORD0;
    float2 uv                                   : TEXCOORD1;
    nointerpolation float4 baseColorFactor      : TEXCOORD2;
    nointerpolation float4 materialParams       : TEXCOORD3;
    float4 worldTangent                         : TEXCOORD4;
    nointerpolation float4 emissiveOcclusion    : TEXCOORD5;
    nointerpolation uint4 textures              : TEXCOORD6;
    nointerpolation uint emissiveTexture        : TEXCOORD7;
};

VSOutput mainVS(VSInput input)
{
    const SceneMaterial material = gSceneMaterials[input.drawIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[input.drawIndex];
    const uint4 streams = gInstanceData[input.drawIndex].vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + input.vertexId);
    const TangentFrame frame = loadVertexTangentFrame(gVertexTangentFrames, streams.y + input.vertexId);
    VSOutput output;
    // `precise`: the velocity pass rebuilds this position and depth-tests it with `Equal`.
    precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
    output.position = mul(uViewProj, worldPosition);
    // Model matrix (not its inverse-transpose): exact for uniform scales used by glTF assets.
    output.worldNormal = transformVector(worldFromLocal, frame.normal);
    output.worldTangent = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
    output.uv = loadVertexUV(gVertexUV0, streams.z + input.vertexId, material.uv0ScaleBias);
    output.baseColorFactor = material.baseColorFactor;
    output.materialParams = material.materialParams;
    output.emissiveOcclusion = material.emissiveOcclusion;
    output.textures = material.textures;
    output.emissiveTexture = material.emissiveTexture.x;
    return output;
}
