// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `BRDF.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0] (NoH, NoV, NoL, roughness)   [1] (N, metallic)   [2] (V, ao)   [3] (L, VoH)   [4] (albedo, f0)
//            [5] (lightColor, unused)
//   results  [0] (distributionGGX, visibilitySmithGGXCorrelated, fresnelSchlick.x, computeSpecularAO)
//            [1] (envBRDFApprox, kPi)   [2] (evaluateBRDF, unused)

#include "/Engine/RenderCore/lighting/BRDF.hlsli"

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;

float4 loadInput(uint caseIndex, uint slot)
{
    return asfloat(gCases.Load4((caseIndex * 6u + slot) * 16u));
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const float4 cosines = loadInput(i, 0u);
    const float4 normalMetallic = loadInput(i, 1u);
    const float4 viewAo = loadInput(i, 2u);
    const float4 lightVoH = loadInput(i, 3u);
    const float4 albedoF0 = loadInput(i, 4u);
    const float3 lightColor = loadInput(i, 5u).xyz;
    const float roughness = cosines.w;
    const float alpha = roughness * roughness;
    const float3 f0 = albedoF0.www;

    gResults[i * 3u] = float4(
        distributionGGX(cosines.x, alpha),
        visibilitySmithGGXCorrelated(cosines.y, cosines.z, alpha),
        fresnelSchlick(lightVoH.w, f0).x,
        computeSpecularAO(cosines.y, viewAo.w, roughness)
    );
    gResults[i * 3u + 1u] = float4(envBRDFApprox(f0, roughness, cosines.y), kPi);
    gResults[i * 3u + 2u] = float4(
        evaluateBRDF(
            normalMetallic.xyz, viewAo.xyz, lightVoH.xyz, albedoF0.xyz, normalMetallic.w, roughness, lightColor
        ),
        0.0f
    );
}
