// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `CullingCommon.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0] (center, radius)   [1] (localConeAxis, coneCutoff)   [2..4] worldFromLocal rows
//            [5..8] viewProj rows   [9..12] hzbViewProj rows   [13..18] frustum planes   [19] (cameraPosition, unused)
//            [20] (viewportSize, hzbSize)   [21] (hzbMaxMip, unused)
//   results  [0] (isSphereInFrustum, isConeBackfacing, isSphereSubpixel, isSphereOccludedByHZB) as 0 / 1

#include "/Engine/RenderCore/culling/CullingCommon.hlsli"

static const uint kInputsPerCase = 22u;

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;
[[vk::binding(3)]] Texture2D<float> gHZB;
[[vk::binding(4)]] SamplerState gPointClampSampler;

float4 loadInput(uint caseIndex, uint slot)
{
    return asfloat(gCases.Load4((caseIndex * kInputsPerCase + slot) * 16u));
}

float4x4 loadMatrix(uint caseIndex, uint firstSlot)
{
    return float4x4(
        loadInput(caseIndex, firstSlot),
        loadInput(caseIndex, firstSlot + 1u),
        loadInput(caseIndex, firstSlot + 2u),
        loadInput(caseIndex, firstSlot + 3u)
    );
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint i = dispatchId.x;
    if (i >= uCaseCount)
    {
        return;
    }
    const float4 sphere = loadInput(i, 0u);
    const float4 cone = loadInput(i, 1u);
    PackedTransform3x4 worldFromLocal;
    worldFromLocal.rows[0] = loadInput(i, 2u);
    worldFromLocal.rows[1] = loadInput(i, 3u);
    worldFromLocal.rows[2] = loadInput(i, 4u);

    CullingViewParams view;
    view.viewProj = loadMatrix(i, 5u);
    view.hzbViewProj = loadMatrix(i, 9u);
    [unroll]
    for (uint plane = 0u; plane < 6u; ++plane)
    {
        view.frustumPlanes[plane] = loadInput(i, 13u + plane);
    }
    view.cameraPosition = loadInput(i, 19u).xyz;
    const float4 sizes = loadInput(i, 20u);
    view.viewportSize = sizes.xy;
    view.hzbSize = sizes.zw;
    view.hzbMaxMip = loadInput(i, 21u).x;

    gResults[i] = float4(
        isSphereInFrustum(view, sphere.xyz, sphere.w) ? 1.0f : 0.0f,
        isConeBackfacing(view, worldFromLocal, sphere.xyz, sphere.w, cone.xyz, cone.w) ? 1.0f : 0.0f,
        isSphereSubpixel(view, sphere.xyz, sphere.w) ? 1.0f : 0.0f,
        isSphereOccludedByHZB(view, gHZB, gPointClampSampler, sphere.xyz, sphere.w) ? 1.0f : 0.0f
    );
}
