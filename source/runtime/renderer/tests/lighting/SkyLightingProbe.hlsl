// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `SkyLighting.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0] (dir, roughness)   [1] (octUV, quadrant, quadrantTexels)
//   results  [0] (octahedralEncode(dir), getIBLAtlasUV(octUV, quadrant, quadrantTexels))
//            [1] (octahedralDecode(octUV), unused)   [2] (samplePrefilteredIBL(dir, roughness), unused)

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;
[[vk::binding(3)]] Texture2D<float4> gSkyIBL;
[[vk::binding(4)]] SamplerState gLinearClampSampler;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const float4 dirRoughness = asfloat(gCases.Load4(i * 32u));
    const float4 atlas = asfloat(gCases.Load4(i * 32u + 16u));

    gResults[i * 3u] = float4(octahedralEncode(dirRoughness.xyz), getIBLAtlasUV(atlas.xy, uint(atlas.z), atlas.w));
    gResults[i * 3u + 1u] = float4(octahedralDecode(atlas.xy), 0.0f);
    gResults[i * 3u + 2u] = float4(
        samplePrefilteredIBL(gSkyIBL, gLinearClampSampler, atlas.w, dirRoughness.xyz, dirRoughness.w), 0.0f
    );
}
