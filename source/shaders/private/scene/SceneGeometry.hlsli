// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Vertex stage shared by shadow cascades, the depth pre-pass, and the G-buffer pass. `$Globals` holds only the pass
// view-projection (`SceneViewGlobals` in `GeometryPasses.cpp`, `-Zpc`); everything per draw comes from the GPU Scene, and
// every vertex attribute is pulled from the split streams (`SceneDrawData.hlsli`).
// Only `materialIndex` rides to the pixel stage; pixel stages read `gMaterialTable[input.materialIndex]` directly.
// Matrix convention (`rendercore/public/scene/GpuMatrixPacking.hpp`, the only upload path): the CPU uploads every
// `float4x4` through `toGpuColumnMajor`, so under `-Zpc` the HLSL matrix equals the CPU `Matrix4x4F` and `mul(M, v)`
// is the CPU `M * v`. Object transforms arrive as `PackedTransform3x4` rows (`toPackedTransform`) read by
// `transformPoint` / `transformVector`, which do not depend on the packing flag.

#pragma once

#include "/Engine/Shaders/private/scene/SceneDrawData.hlsli"

float4x4 uViewProj;

// Binding 2: pixel stage resource index 1 (right after `gMaterialTable` at binding 1 / index 0).
[[vk::binding(2)]] SamplerState gMaterialSampler;

struct VSOutput
{
    float4 position                    : SV_Position;
    float3 worldNormal                 : TEXCOORD0;
    float2 uv                          : TEXCOORD1;
    float4 worldTangent                : TEXCOORD2;
    nointerpolation uint materialIndex : TEXCOORD3;
};

VSOutput mainVS(VSInput input)
{
    const SceneInstanceData instance = gInstanceData[input.drawIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[input.drawIndex];
    const uint4 streams = instance.vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + input.vertexId);
    const TangentFrame frame = loadVertexTangentFrame(gVertexTangentFrames, streams.y + input.vertexId);
    VSOutput output;
    // `precise`: the velocity pass rebuilds this position and depth-tests it with `Equal`.
    precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
    output.position = mul(uViewProj, worldPosition);
    // Model matrix (not its inverse-transpose): exact for uniform scales used by glTF assets.
    output.worldNormal = transformVector(worldFromLocal, frame.normal);
    output.worldTangent = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
    output.uv = loadVertexUV(gVertexUV0, streams.z + input.vertexId, instance.uv0ScaleBias);
    output.materialIndex = instance.materialIndex;
    return output;
}
