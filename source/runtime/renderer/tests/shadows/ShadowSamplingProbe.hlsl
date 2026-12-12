// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `ShadowSampling.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0] (worldPos, cameraDist)   [1] (N, cascadeIndex)   [2] (loadCoord, unused)   [3] splits   [4] params
//            [5 + 4c + r] row r of `viewProj[c]`
//   results  [0] (selectShadowCascade, computeShadowFade, loadShadowCascadeDepth, sampleShadowCascade)
//            [1] (evaluateCascadedShadow, unused)

#include "/Engine/RenderCore/lighting/ShadowSampling.hlsli"

static const uint kInputsPerCase = 5u + 4u * GP_SHADOW_CASCADE_COUNT;

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;
[[vk::binding(3)]] Texture2D<float> gShadowCascade0;
[[vk::binding(4)]] Texture2D<float> gShadowCascade1;
[[vk::binding(5)]] Texture2D<float> gShadowCascade2;
[[vk::binding(6)]] Texture2D<float> gShadowCascade3;

float4 loadInput(uint caseIndex, uint slot)
{
    return asfloat(gCases.Load4((caseIndex * kInputsPerCase + slot) * 16u));
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const float4 positionDistance = loadInput(i, 0u);
    const float4 normalCascade = loadInput(i, 1u);
    const int2 loadCoord = int2(loadInput(i, 2u).xy);

    CascadeShadowParams shadow;
    shadow.splits = loadInput(i, 3u);
    shadow.params = loadInput(i, 4u);
    [unroll]
    for (uint c = 0u; c < GP_SHADOW_CASCADE_COUNT; ++c)
    {
        shadow.viewProj[c] = float4x4(
            loadInput(i, 5u + 4u * c), loadInput(i, 6u + 4u * c), loadInput(i, 7u + 4u * c), loadInput(i, 8u + 4u * c)
        );
    }

    const float3 worldPos = positionDistance.xyz;
    const float cameraDist = positionDistance.w;
    const float3 N = normalCascade.xyz;
    const uint cascadeIndex = uint(normalCascade.w);
    gResults[i * 2u] = float4(
        float(selectShadowCascade(shadow.splits, cameraDist)),
        computeShadowFade(shadow.splits, cameraDist),
        loadShadowCascadeDepth(
            gShadowCascade0, gShadowCascade1, gShadowCascade2, gShadowCascade3, cascadeIndex, loadCoord
        ),
        sampleShadowCascade(
            gShadowCascade0, gShadowCascade1, gShadowCascade2, gShadowCascade3, shadow, cascadeIndex, worldPos, N
        )
    );
    gResults[i * 2u + 1u] = float4(
        evaluateCascadedShadow(
            gShadowCascade0, gShadowCascade1, gShadowCascade2, gShadowCascade3, shadow, worldPos, N, cameraDist
        ),
        0.0f,
        0.0f,
        0.0f
    );
}
