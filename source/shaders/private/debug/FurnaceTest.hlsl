// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// White furnace for the layered BSDF (`/Engine/RenderCore/material/MaterialLayers.hlsli`): under a uniform white sky,
// a white material must return exactly the energy it receives. Each case integrates `evaluateMaterialLayers` (the
// function the shading passes call) over the hemisphere for one closure type, view angle, and roughness.
//
// Integration: three stratified sample grids, one per strategy (uniform hemisphere, visible normals of the primary
// lobe, visible normals of the secondary lobe: coat or second specular), combined with the balance heuristic. Each
// strategy covers what the others miss (grazing sheen, mirror-like lobes), so the estimate is accurate to a few
// tenths of a percent at every roughness. The `w` result re-estimates green with `sampleMaterialLayers` /
// `getMaterialLayersPdf` alone (the path tracers' sampler), so it must agree with the MIS estimate.
//
// Glass (closure 7) has no surface lobe in the stack yet; its case re-runs the LUT's glass integral on a finer grid,
// so the result is the baked table's error: the compensated energy `E_fine / E_lut` of the rough interface.
//
// Binding contract: `renderer/tests/support/ShaderProbe.hpp`. Per case:
//   inputs   [0] (closure, NoV, roughness, unused)
//   results  [0] (returned energy r, g, b, sampled g)    glass: (E_fine / E_lut enter, exit, E_fine enter, E_lut enter)

#include "/Engine/RenderCore/material/MaterialLayers.hlsli"
#include "/Engine/Shaders/private/materials/EnergyLutIntegrals.hlsli"

#define FURNACE_CLOSURE_METAL_SPECULAR      0
#define FURNACE_CLOSURE_DIELECTRIC_DIFFUSE  1
#define FURNACE_CLOSURE_DUAL_SPECULAR       2
#define FURNACE_CLOSURE_ANISOTROPIC         3
#define FURNACE_CLOSURE_CLEAR_COAT          4
#define FURNACE_CLOSURE_SHEEN               5
#define FURNACE_CLOSURE_THIN_FILM           6
#define FURNACE_CLOSURE_GLASS               7

static const uint kFurnaceSampleGrid = 96u;   // Samples per axis of each strategy.

uint uCaseCount;
uint3 uPad;

[[vk::binding(1)]] ByteAddressBuffer gCases;
[[vk::binding(2)]] RWStructuredBuffer<float4> gResults;
[[vk::binding(3)]] Texture2DArray<float2> gEnergyLut;
[[vk::binding(4)]] SamplerState gLinearClampSampler;

/// White material of one closure type; every closure but the one under test keeps its default.
MaterialSlab makeFurnaceSlab(uint closure, float roughness)
{
    const float3 white = float3(1.0f, 1.0f, 1.0f);
    MaterialSlab slab = makeMaterialSlab(white, 0.0f, roughness);
    switch (closure)
    {
        case FURNACE_CLOSURE_METAL_SPECULAR:
            slab = makeMaterialSlab(white, 1.0f, roughness);
            break;
        case FURNACE_CLOSURE_DUAL_SPECULAR:
            slab.secondRoughness = lerp(roughness, 1.0f, 0.5f);
            slab.secondLobeWeight = 0.4f;
            break;
        case FURNACE_CLOSURE_ANISOTROPIC:
            slab.anisotropy = 0.8f;
            break;
        case FURNACE_CLOSURE_CLEAR_COAT:
            slab.clearCoat = 1.0f;
            slab.clearCoatRoughness = roughness;
            slab.roughness = 1.0f - roughness;
            break;
        case FURNACE_CLOSURE_SHEEN:
            slab.sheenColor = white;
            slab.sheenRoughness = roughness;
            slab.roughness = 0.5f;
            break;
        case FURNACE_CLOSURE_THIN_FILM:
            slab.thinFilmThickness = 450.0f;
            slab.thinFilmIor = 1.33f;
            break;
        default:
            break;
    }
    return slab;
}

/// Energy a white `closure` slab returns toward `N.V = NoV` under a uniform unit sky.
float3 integrateFurnace(uint closure, float NoV, float roughness)
{
    const float3 N = float3(0.0f, 0.0f, 1.0f);
    const float3 V = float3(sqrt(saturate(1.0f - NoV * NoV)), 0.0f, NoV);
    const MaterialSlab slab = makeFurnaceSlab(closure, roughness);
    const MaterialLayersContext ctx =
        prepareMaterialLayers(slab, N, V, float3(1.0f, 0.0f, 0.0f), gEnergyLut, gLinearClampSampler);
    const float secondAlpha = (ctx.coatAlbedo > 0.0f) ? ctx.coatAlpha : ctx.secondAlpha;
    const float uniformPdf = 1.0f / (2.0f * kPi);
    const float sampleCount = float(kFurnaceSampleGrid * kFurnaceSampleGrid);

    float3 energy = float3(0.0f, 0.0f, 0.0f);
    for (uint strategy = 0u; strategy < 3u; ++strategy)
    {
        for (uint j = 0u; j < kFurnaceSampleGrid; ++j)
        {
            for (uint i = 0u; i < kFurnaceSampleGrid; ++i)
            {
                const float2 u = getStratumCenter(i, j, kFurnaceSampleGrid);
                float3 L;
                if (strategy == 0u)
                {
                    const float sinTheta = sqrt(1.0f - u.y * u.y);
                    L = float3(sinTheta * cos(2.0f * kPi * u.x), sinTheta * sin(2.0f * kPi * u.x), u.y);
                }
                else
                {
                    const float alphaT = (strategy == 1u) ? ctx.alphaT : secondAlpha;
                    const float alphaB = (strategy == 1u) ? ctx.alphaB : secondAlpha;
                    L = reflect(-V, sampleGGXVisibleNormal(V, alphaT, alphaB, u));
                }
                if (L.z <= 0.0f)
                {
                    continue;
                }
                const float pdfSum = uniformPdf + getVisibleNormalReflectionPdf(V, L, ctx.alphaT, ctx.alphaB) +
                                     getVisibleNormalReflectionPdf(V, L, secondAlpha, secondAlpha);
                energy += evaluateMaterialLayers(ctx, V, L, gEnergyLut, gLinearClampSampler) / pdfSum;
            }
        }
    }
    return energy / sampleCount;
}

/// Same energy as `integrateFurnace`, estimated with the path tracers' lobe sampler (`sampleMaterialLayers`): a
/// mismatch between its directions and `getMaterialLayersPdf` shows up as a different total. The lobe choice is taken
/// in expectation (each lobe's grid weighted by its selection probability), so only the direction is quadrature.
float integrateFurnaceSampled(uint closure, float NoV, float roughness)
{
    const float3 N = float3(0.0f, 0.0f, 1.0f);
    const float3 V = float3(sqrt(saturate(1.0f - NoV * NoV)), 0.0f, NoV);
    const MaterialLayersContext ctx = prepareMaterialLayers(
        makeFurnaceSlab(closure, roughness), N, V, float3(1.0f, 0.0f, 0.0f), gEnergyLut, gLinearClampSampler
    );
    const MaterialLobeProbabilities probabilities = getMaterialLobeProbabilities(ctx);
    const float secondWeight = saturate(ctx.slab.secondLobeWeight);
    // Selection intervals of `u.x`: diffuse, second specular, primary specular, coat.
    const float lobeStart[4] = { 0.0f, probabilities.diffuse, probabilities.diffuse + probabilities.specular * secondWeight,
                                 probabilities.diffuse + probabilities.specular };
    const float lobeWidth[4] = { probabilities.diffuse, probabilities.specular * secondWeight,
                                 probabilities.specular * (1.0f - secondWeight), probabilities.coat };

    float energy = 0.0f;
    for (uint lobe = 0u; lobe < 4u; ++lobe)
    {
        if (lobeWidth[lobe] <= 0.0f)
        {
            continue;
        }
        const float lobeU = lobeStart[lobe] + 0.5f * lobeWidth[lobe];
        float lobeEnergy = 0.0f;
        for (uint j = 0u; j < kFurnaceSampleGrid; ++j)
        {
            for (uint i = 0u; i < kFurnaceSampleGrid; ++i)
            {
                float pdf;
                const float3 L =
                    sampleMaterialLayers(ctx, V, float3(lobeU, getStratumCenter(i, j, kFurnaceSampleGrid)), pdf);
                if (pdf > 0.0f)
                {
                    lobeEnergy += evaluateMaterialLayers(ctx, V, L, gEnergyLut, gLinearClampSampler).y / pdf;
                }
            }
        }
        energy += lobeWidth[lobe] * lobeEnergy;
    }
    return energy / float(kFurnaceSampleGrid * kFurnaceSampleGrid);
}

/// The glass row: (E_fine / E_lut entering, exiting, E_fine entering, E_lut entering).
float4 checkGlassTable(float NoV, float roughness)
{
    const uint fineGrid = 2u * kEnergyLutGlassGrid;
    const float enterFine = integrateGlassAlbedo(NoV, roughness, kEnergyLutGlassIor, fineGrid);
    const float exitFine = integrateGlassAlbedo(NoV, roughness, 1.0f / kEnergyLutGlassIor, fineGrid);
    const float2 baked = sampleEnergyLut(gEnergyLut, gLinearClampSampler, GP_ENERGY_LUT_LAYER_GLASS, NoV, roughness);
    return float4(enterFine / max(baked.x, 0.0001f), exitFine / max(baked.y, 0.0001f), enterFine, baked.x);
}

[numthreads(64, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint caseIndex = dispatchId.x;
    if (caseIndex >= uCaseCount)
    {
        return;
    }
    const float4 input = asfloat(gCases.Load4(caseIndex * 16u));
    const uint closure = uint(input.x + 0.5f);
    const float NoV = input.y;
    const float roughness = input.z;
    if (closure == FURNACE_CLOSURE_GLASS)
    {
        gResults[caseIndex] = checkGlassTable(NoV, roughness);
        return;
    }
    gResults[caseIndex] = float4(integrateFurnace(closure, NoV, roughness), integrateFurnaceSampled(closure, NoV, roughness));
}
