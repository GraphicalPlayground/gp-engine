// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Importance-Sampling CDF Builder (RND-1401):
//   - Single-workgroup scalable chunked prefix scan + normalization over `gEmitterWeights[0..emitterCount-1]`.
//   - Writes normalized monotonic `gOutCdf[i] = prefixSum[i] / totalWeight` (`gOutCdf[N-1] == 1.0`).
//   - Supports arbitrary emitter counts (1,000 - 100,000+ emitters) in a single dispatch of `[numthreads(256, 1, 1)]`.

#include "/Engine/Shaders/private/lighting/LightTree.hlsli"

struct BuildCdfParams
{
    uint  emitterCount;
    uint  pad0;
    uint  pad1;
    uint  pad2;
};

// Loose global struct: packed into `$Globals` (binding 0), the engine's parameter convention.
BuildCdfParams gParams;
[[vk::binding(1, 0)]] StructuredBuffer<float> gEmitterWeights : register(t0);
[[vk::binding(2, 0)]] RWStructuredBuffer<float> gOutCdf : register(u0);

groupshared float gsPartialSums[256];
groupshared float gsTotalWeight;

[numthreads(256, 1, 1)]
void mainCS(uint3 gtid : SV_GroupThreadID)
{
    const uint tid = gtid.x;
    const uint n = gParams.emitterCount;
    if (n == 0u)
    {
        return;
    }

    const uint chunkSize = (n + 255u) / 256u;
    const uint beginIdx = tid * chunkSize;
    const uint endIdx = min(beginIdx + chunkSize, n);

    // Phase 1: each thread computes its local inclusive prefix sum over its contiguous chunk.
    float localSum = 0.0f;
    for (uint i = beginIdx; i < endIdx; ++i)
    {
        localSum += max(gEmitterWeights[i], 0.0f);
        gOutCdf[i] = localSum;
    }
    gsPartialSums[tid] = localSum;
    GroupMemoryBarrierWithGroupSync();

    // Phase 2: Hillis-Steele inclusive scan across the 256 per-thread chunk totals in LDS.
    [unroll]
    for (uint offset = 1u; offset < 256u; offset <<= 1u)
    {
        const float addVal = (tid >= offset) ? gsPartialSums[tid - offset] : 0.0f;
        GroupMemoryBarrierWithGroupSync();
        gsPartialSums[tid] += addVal;
        GroupMemoryBarrierWithGroupSync();
    }

    if (tid == 255u)
    {
        gsTotalWeight = gsPartialSums[255u];
    }
    GroupMemoryBarrierWithGroupSync();

    // Phase 3: add preceding chunk prefix and normalize to [0, 1].
    const float baseOffset = (tid > 0u) ? gsPartialSums[tid - 1u] : 0.0f;
    const float total = gsTotalWeight;
    const float invTotal = (total > 0.0f) ? rcp(total) : 0.0f;
    const float invN = rcp(float(n));

    for (uint i = beginIdx; i < endIdx; ++i)
    {
        float normVal = (total > 0.0f) ? ((baseOffset + gOutCdf[i]) * invTotal) : (float(i + 1u) * invN);
        if (i == (n - 1u))
        {
            normVal = 1.0f;
        }
        gOutCdf[i] = normVal;
    }
}
