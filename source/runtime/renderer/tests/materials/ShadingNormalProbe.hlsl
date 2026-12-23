// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `ShadingNormal.tests.cpp` (binding contract: `support/ShaderProbe.hpp`). Per case:
//   inputs   [0..2] rows of a world transform. The local surface is flat: tangent +X, bitangent +Y, normal +Z.
//   results  [0] (world normal, bitangent sign)
//            [1] (normal seen from behind, facing side seen from the front)
//            [2] light from behind: (double-sided, single-sided); light from the front: (double-sided, single-sided)

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/Shaders/private/materials/ShadingNormal.hlsli"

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
    PackedTransform3x4 transform;
    [unroll]
    for (uint row = 0u; row < 3u; ++row)
    {
        transform.rows[row] = asfloat(gCases.Load4((i * 3u + row) * 16u));
    }
    TangentFrame local;
    local.normal = float3(0.0f, 0.0f, 1.0f);
    local.tangent = float3(1.0f, 0.0f, 0.0f);
    local.bitangentSign = 1.0f;
    const TangentFrame world = transformTangentFrame(transform, local);

    // The winding normal of the transformed triangle: a mirrored transform turns it over.
    const float3 winding =
        cross(transformVector(transform, float3(1.0f, 0.0f, 0.0f)), transformVector(transform, float3(0.0f, 1.0f, 0.0f)));
    const float3 front = normalize(world.normal + 0.3f * normalize(world.tangent));
    const float3 back = -front;
    gResults[i * 3u] = float4(world.normal, world.bitangentSign);
    gResults[i * 3u + 1u] = float4(
        turnNormalToViewer(world.normal, getFacingSide(winding, world.normal, back), back),
        getFacingSide(winding, world.normal, front)
    );
    gResults[i * 3u + 2u] = float4(
        getSheetVisibility(true, world.normal, back), getSheetVisibility(false, world.normal, back),
        getSheetVisibility(true, world.normal, front), getSheetVisibility(false, world.normal, front)
    );
}
