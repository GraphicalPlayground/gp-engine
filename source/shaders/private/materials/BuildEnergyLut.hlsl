// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Builds the layered BSDF's energy tables (`/Engine/RenderCore/material/EnergyConservation.hlsli` describes each
// layer). Runs once, the first frame the renderer shades: one thread per texel, `z` selects the layer.
// The integrals themselves live in `EnergyLutIntegrals.hlsli`.

#include "/Engine/Shaders/private/materials/EnergyLutIntegrals.hlsli"

[[vk::binding(0)]] [[vk::image_format("rg16f")]] RWTexture2DArray<float2> gEnergyLut;

[numthreads(8, 8, 1)]
void mainCS(uint3 texel : SV_DispatchThreadID)
{
    if (any(texel.xy >= uint2(GP_ENERGY_LUT_SIZE, GP_ENERGY_LUT_SIZE)) || texel.z >= GP_ENERGY_LUT_LAYER_COUNT)
    {
        return;
    }
    const float NoV = max(getEnergyLutGridValue(texel.x), kEnergyLutMinNoV);
    const float roughness = getEnergyLutGridValue(texel.y);

    float2 value = float2(0.0f, 0.0f);
    switch (texel.z)
    {
        case GP_ENERGY_LUT_LAYER_SPECULAR:
            value = integrateSpecularSplitSum(NoV, roughness, kEnergyLutSpecularGrid);
            break;
        case GP_ENERGY_LUT_LAYER_GLASS:
            value = float2(
                integrateGlassAlbedo(NoV, roughness, kEnergyLutGlassIor, kEnergyLutGlassGrid),
                integrateGlassAlbedo(NoV, roughness, 1.0f / kEnergyLutGlassIor, kEnergyLutGlassGrid)
            );
            break;
        case GP_ENERGY_LUT_LAYER_DIFFUSE:
            value = integrateDiffuseCoupling(NoV, roughness);
            break;
        case GP_ENERGY_LUT_LAYER_SHEEN:
            value = float2(integrateSheenAlbedo(NoV, roughness, kEnergyLutSheenGrid), 0.0f);
            break;
        default:
            break;
    }
    gEnergyLut[texel] = value;
}
