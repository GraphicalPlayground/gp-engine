// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `LightTree.tests.cpp`: draws `sampleCount` stratified emitters with one of the shipped
// `LightTree.hlsli` samplers and writes the one-sample estimator `weight / pdf`. An unbiased sampler averages to the
// total weight, so the test checks the estimator mean against the CPU sum.

#include "/Engine/Shaders/private/lighting/LightTree.hlsli"

static const uint kProbeModeAlias = 0u;
static const uint kProbeModeCdf   = 1u;   // Any other value traverses the hierarchical tree.

// `$Globals` mirrors `SampleProbeParamsGpu` (32 bytes).
uint emitterCount;
uint analyticCount;
uint sampleCount;
uint mode;
float3 shadingPos;
float pad;

[[vk::binding(1)]] StructuredBuffer<float> gWeights;
[[vk::binding(2)]] StructuredBuffer<LightAliasEntry> gAliasTable;
[[vk::binding(3)]] StructuredBuffer<float> gCdf;
[[vk::binding(4)]] StructuredBuffer<LightTreeNode> gNodes;
[[vk::binding(5)]] RWStructuredBuffer<float> gOutEstimates;

/// PCG hash to `[0, 1)`; mirrors `hashUniformCpu` in the test.
float hashUniform(uint idx)
{
    uint x = idx * 747796405u + 2891336453u;
    x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
    x = (x >> 22u) ^ x;
    return float(x) * 2.3283064365386962890625e-10f;
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint i = dtid.x;
    if (i >= sampleCount)
    {
        return;
    }

    // Stratified jitter: one sample per `[i, i + 1) / sampleCount` stratum.
    const float u = (float(i) + hashUniform(i + 17u)) / float(sampleCount);

    uint index = 0u;
    float pdf = 0.0f;
    if (mode == kProbeModeAlias)
    {
        const LightSample s = sampleLightAliasTable(gAliasTable, emitterCount, u);
        index = s.globalIndex;
        pdf = s.pdf;
    }
    else if (mode == kProbeModeCdf)
    {
        sampleLightCdfBinarySearch(gCdf, emitterCount, u, index, pdf);
    }
    else
    {
        const LightSample s = sampleLightTreeHierarchical(gNodes, analyticCount, shadingPos, u);
        index = s.globalIndex;
        pdf = s.pdf;
    }

    gOutEstimates[i] = (pdf > 1e-12f) ? (gWeights[index] / pdf) : 0.0f;
}
