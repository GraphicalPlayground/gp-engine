// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `TextureUpload.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Samples one texel of a
// renderer-owned texture through the bindless heap, with the declaration matching its dimension. Per case:
//   inputs   [0] (dimension, bindless slot, lod bits, unused) as uint bits   [1] (coordinate xyz, unused)
//            dimension: 0 = Texture2D (uv), 1 = Texture2DArray (uv, layer), 2 = TextureCube (direction),
//                       3 = Texture3D (uvw)
//   results  [0] (sampled red channel, unused, unused, unused)

#include "/Engine/Shaders/private/common/BindlessTextures.hlsli"

static const uint kInputsPerCase = 2u;

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;
[[vk::binding(3)]] SamplerState gPointClampSampler;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint caseIndex = dispatchId.x;
    if (caseIndex >= uCaseCount)
    {
        return;
    }

    const uint4 header = gCases.Load4(caseIndex * kInputsPerCase * 16u);
    const float3 coord = asfloat(gCases.Load4((caseIndex * kInputsPerCase + 1u) * 16u)).xyz;
    const uint slot = header.y;
    const float lod = asfloat(header.z);

    float value = -1.0f;
    if (header.x == 0u)
    {
        value = gBindlessTextures2D[NonUniformResourceIndex(slot)].SampleLevel(gPointClampSampler, coord.xy, lod).r;
    }
    else if (header.x == 1u)
    {
        value = gBindlessTextures2DArray[NonUniformResourceIndex(slot)].SampleLevel(gPointClampSampler, coord, lod).r;
    }
    else if (header.x == 2u)
    {
        value = gBindlessTexturesCube[NonUniformResourceIndex(slot)].SampleLevel(gPointClampSampler, coord, lod).r;
    }
    else if (header.x == 3u)
    {
        value = gBindlessTextures3D[NonUniformResourceIndex(slot)].SampleLevel(gPointClampSampler, coord, lod).r;
    }
    gResults[caseIndex] = float4(value, 0.0f, 0.0f, 0.0f);
}
