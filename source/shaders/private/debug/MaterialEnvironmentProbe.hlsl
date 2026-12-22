// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Raster side of the layered BSDF done gate: what the raster shading passes return for one material table entry
// under a uniform unit sky. The split-sum response (`evaluateMaterialEnvironment`) then reduces to the sum of its
// weights, since the diffuse irradiance and every prefiltered radiance are 1. `PathTracer.tests.cpp` path traces the
// same entry under the same sky and compares.
//
// Binding contract: `renderer/tests/support/ShaderProbe.hpp`. Per case:
//   inputs   [0..11] one `GpuMaterial` (192 bytes)    [12] (N.V, unused, unused, unused)
//   results  [0] (raster response r, g, b, unused)

#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"

static const uint kProbeCaseStride = 13u * 16u;   // Bytes of one case: a material and the view row.

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;
[[vk::binding(3)]] Texture2DArray<float2> gEnergyLut;
[[vk::binding(4)]] SamplerState gLinearClampSampler;

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint caseIndex = dispatchId.x;
    if (caseIndex >= uCaseCount)
    {
        return;
    }
    const uint caseOffset = caseIndex * kProbeCaseStride;
    const GpuMaterial material = gCases.Load<GpuMaterial>(caseOffset);
    const float NoV = asfloat(gCases.Load(caseOffset + 192u));

    const float3 N = float3(0.0f, 0.0f, 1.0f);
    const float3 V = float3(sqrt(saturate(1.0f - NoV * NoV)), 0.0f, NoV);
    // Base maps are white: the factors are the sampled base, as the path tracer's primary hit carries them. The zero
    // tangent matches the path tracer's primary hit (a frame built from `N`).
    const MaterialSlab slab = makeMaterialSlabFromTable(
        material, material.baseColorFactor.rgb, material.materialParams.x, clamp(material.materialParams.y, 0.04f, 1.0f)
    );
    const MaterialLayersContext ctx =
        prepareMaterialLayers(slab, N, V, float3(0.0f, 0.0f, 0.0f), gEnergyLut, gLinearClampSampler);
    const MaterialEnvironmentResponse environment = evaluateMaterialEnvironment(ctx);
    gResults[caseIndex] = float4(environment.diffuse + environment.specular + environment.coat, 0.0f);
}
