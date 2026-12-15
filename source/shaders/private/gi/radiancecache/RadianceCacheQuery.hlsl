// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.2 World Radiance Cache Batch Query Shader (used by long-range ray lookups and GPU verification tests).

#include "/Engine/Shaders/private/gi/radiancecache/RadianceCacheCommon.hlsli"

RadianceCacheParamsGpu uParams;
uint4 uQueryCount;   // x = number of queries

[[vk::binding(1)]] Texture2D<float4> gProbeRadianceAtlas;
[[vk::binding(2)]] StructuredBuffer<float4> gQueryPosAndDir;   // 2 float4s per query: [2*i]=pos, [2*i+1]=dir
[[vk::binding(3)]] RWStructuredBuffer<float4> gQueryOutRadiance;

[numthreads(64, 1, 1)]
void queryRadianceCacheCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint idx = dispatchId.x;
    if (idx >= uQueryCount.x)
    {
        return;
    }

    const float3 worldPos = gQueryPosAndDir[idx * 2u].xyz;
    const float3 rayDir = normalize(gQueryPosAndDir[idx * 2u + 1u].xyz);
    const float3 radiance = sampleRadianceCache(gProbeRadianceAtlas, uParams, worldPos, rayDir);
    gQueryOutRadiance[idx] = float4(radiance, 1.0f);
}
