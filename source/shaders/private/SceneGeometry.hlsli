// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Vertex stage shared by shadow cascades, the depth pre-pass, and the G-buffer pass. `$Globals` holds only the pass
// view-projection (`SceneViewGlobals` in `GeometryPasses.cpp`, `-Zpc`); everything per draw comes from `gDrawData`.
// Material constants and heap slots ride to the pixel stage in flat interpolants, so the pixel stages own no globals
// and only bind the material sampler.

#pragma once

#include "SceneDrawData.hlsli"

float4x4 uViewProj;

// Binding 2: `$Globals` (0) and `gDrawData` (1) own the lower slots of the vertex stage, which sees this too.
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
    const DrawData draw = gDrawData[input.drawIndex];
    VSOutput output;
    // `precise`: the velocity pass rebuilds this position and depth-tests it with `Equal`.
    precise const float4 worldPosition = mul(draw.model, float4(input.inPosition, 1.0f));
    output.position = mul(uViewProj, worldPosition);
    // Model matrix (not its inverse-transpose): exact for uniform scales used by glTF assets.
    output.worldNormal = mul((float3x3)draw.model, input.inNormal);
    output.worldTangent = float4(mul((float3x3)draw.model, input.inTangent.xyz), input.inTangent.w);
    output.uv = input.inUV;
    output.baseColorFactor = draw.baseColorFactor;
    output.materialParams = draw.materialParams;
    output.emissiveOcclusion = draw.emissiveOcclusion;
    output.textures = draw.textures;
    output.emissiveTexture = draw.emissiveTexture.x;
    return output;
}
