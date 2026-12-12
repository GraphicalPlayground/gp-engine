// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `ScreenSpace.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0] (uv, ndc)
//   results  [0] (uvToNDC(uv), ndcToUV(ndc))

#include "/Engine/RenderCore/scene/ScreenSpace.hlsli"

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const float4 input = asfloat(gCases.Load4(i * 16u));
    gResults[i] = float4(uvToNDC(input.xy), ndcToUV(input.zw));
}
