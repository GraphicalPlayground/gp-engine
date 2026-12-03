// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Vertex stage shared by shadow cascades, the depth pre-pass, and the G-buffer pass. Loose globals pack into `$Globals`
// matching `SceneDrawGlobals` in `DeferredRenderer.cpp` byte-for-byte (`-Zpc`). Material constants ride to the pixel
// stage in flat interpolants, so the pixel stages own no globals and their resources start at binding 0.

#pragma once

float4x4 uMVP;
float4x4 uModel;
float4 uBaseColorFactor;
float4 uMaterialParams;     // x: metallic, y: roughness, z: alpha cutoff, w: normal scale.
float4 uEmissiveOcclusion;  // xyz: linear emissive factor * strength, w: occlusion strength.

struct VSInput
{
    float3 inPosition : POSITION;
    float3 inNormal   : NORMAL;
    float2 inUV       : TEXCOORD0;
    float4 inTangent  : TANGENT;
};

struct VSOutput
{
    float4 position                             : SV_Position;
    float3 worldNormal                          : TEXCOORD0;
    float2 uv                                   : TEXCOORD1;
    nointerpolation float4 baseColorFactor      : TEXCOORD2;
    nointerpolation float4 materialParams       : TEXCOORD3;
    float4 worldTangent                         : TEXCOORD4;
    nointerpolation float4 emissiveOcclusion    : TEXCOORD5;
};

VSOutput mainVS(VSInput input)
{
    VSOutput output;
    output.position = mul(uMVP, float4(input.inPosition, 1.0f));
    // Model matrix (not its inverse-transpose): exact for uniform scales used by glTF assets.
    output.worldNormal = mul((float3x3)uModel, input.inNormal);
    output.worldTangent = float4(mul((float3x3)uModel, input.inTangent.xyz), input.inTangent.w);
    output.uv = input.inUV;
    output.baseColorFactor = uBaseColorFactor;
    output.materialParams = uMaterialParams;
    output.emissiveOcclusion = uEmissiveOcclusion;
    return output;
}
