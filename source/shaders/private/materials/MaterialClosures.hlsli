// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Bridges the material table (`GpuMaterial`, `GpuScene.hlsli`) to the layered BSDF library (`MaterialLayers.hlsli`):
// - `makeMaterialSlabFromTable` turns one table entry plus its sampled base maps into the pixel's full closure stack.
// - The material AOV (`AovMaterial`, R32G32_UInt) carries what a later full-screen pass needs to rebuild that stack
//   from the G-buffer: `x` = material index + 1 (`0` = no surface), `y` = octahedral shading tangent (unorm16 x 2).
//
// Only the multi-closure tier pays for the closure cache line: a material without `GP_MATERIAL_LAYERED_CLOSURE_FLAGS`
// returns the plain slab before any closure field is read.

#pragma once

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/RenderCore/material/MaterialLayers.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

/// Builds the closure stack of a material table entry over its sampled metallic-roughness base.
MaterialSlab makeMaterialSlabFromTable(GpuMaterial material, float3 baseColor, float metallic, float roughness)
{
    MaterialSlab slab = makeMaterialSlab(baseColor, metallic, roughness);
    const uint flags = material.textures2AndFlags.y;
    if ((flags & GP_MATERIAL_LAYERED_CLOSURE_FLAGS) == 0u)
    {
        return slab;
    }

    // shortcut: closure factors only (coat / sheen / anisotropy / film textures are not sampled), sample them when an
    // imported asset needs per-texel closures.
    if ((flags & GP_MATERIAL_FLAG_HAS_CLEARCOAT) != 0u)
    {
        slab.clearCoat = saturate(material.transmissionClearcoat.z);
        slab.clearCoatRoughness = saturate(material.transmissionClearcoat.w);
    }
    if ((flags & GP_MATERIAL_FLAG_HAS_SHEEN) != 0u)
    {
        slab.sheenColor = max(material.closureSheen.rgb, 0.0f);
        slab.sheenRoughness = saturate(material.closureSheen.w);
    }
    if ((flags & GP_MATERIAL_FLAG_HAS_ANISOTROPY) != 0u)
    {
        slab.anisotropy = clamp(material.closureSpecular.x, -1.0f, 1.0f);
    }
    if ((flags & GP_MATERIAL_FLAG_HAS_DUAL_SPECULAR) != 0u)
    {
        slab.secondRoughness = saturate(material.closureSpecular.z);
        slab.secondLobeWeight = saturate(material.closureSpecular.w);
    }
    if ((flags & GP_MATERIAL_FLAG_HAS_THIN_FILM) != 0u)
    {
        slab.thinFilmWeight = saturate(material.closureThinFilm.x);
        slab.thinFilmThickness = max(material.closureThinFilm.y, 0.0f);
        slab.thinFilmIor = max(material.closureThinFilm.z, 1.0f);
    }
    if ((flags & GP_MATERIAL_FLAG_HAS_SUBSURFACE) != 0u)
    {
        slab.subsurfaceMeanFreePath = max(material.closureSubsurface.rgb, 0.0f);
        slab.subsurfaceProfileId = (uint)material.closureSubsurface.w;
    }
    return slab;
}

/// Perceptual roughness of the one lobe a pixel's reflection rays follow, along its sharpest axis: the coat when there is
/// one. The probe light is round, so a stretched lobe counts as sharp as its narrow side.
/// shortcut: the base below a coat reads the blurrier probe light, trace it too when a coated smooth metal needs it.
float getReflectionLobeRoughness(MaterialSlab slab)
{
    return (slab.clearCoat > 0.0f) ? slab.clearCoatRoughness : slab.roughness * sqrt(1.0f - abs(slab.anisotropy));
}

/// Rotates the mesh tangent by the material's anisotropy rotation (toward the bitangent); the result is the tangent
/// `prepareMaterialLayers` stretches the primary lobe along.
float3 getMaterialAnisotropyTangent(GpuMaterial material, float3 T, float3 B)
{
    if ((material.textures2AndFlags.y & GP_MATERIAL_FLAG_HAS_ANISOTROPY) == 0u)
    {
        return T;
    }
    float sinRotation;
    float cosRotation;
    sincos(material.closureSpecular.y, sinRotation, cosRotation);
    return T * cosRotation + B * sinRotation;
}

/// Packs a material index and a unit shading tangent into one `AovMaterial` texel.
uint2 packMaterialAov(uint materialIndex, float3 tangent)
{
    const uint2 octahedral = (uint2)round(saturate(octahedralEncode(tangent)) * 65535.0f);
    return uint2(materialIndex + 1u, octahedral.x | (octahedral.y << 16u));
}

/// True when an `AovMaterial` texel holds a surface (sky and cleared pixels hold `0`).
bool hasMaterialAovSurface(uint2 packedAov)
{
    return packedAov.x != 0u;
}

/// Material index of an `AovMaterial` texel that holds a surface.
uint getMaterialAovIndex(uint2 packedAov)
{
    return packedAov.x - 1u;
}

/// Unit shading tangent of an `AovMaterial` texel.
float3 getMaterialAovTangent(uint2 packedAov)
{
    const float2 octahedral = float2(packedAov.y & 0xFFFFu, packedAov.y >> 16u) / 65535.0f;
    return octahedralDecode(octahedral);
}

/// Rebuilds a pixel's closure stack from the G-buffer base and its `AovMaterial` texel; the plain slab and the
/// geometric fallback tangent when the texel holds no surface.
MaterialSlab makeMaterialSlabFromAov(
    StructuredBuffer<GpuMaterial> materialTable,
    uint2 packedAov,
    float3 baseColor,
    float metallic,
    float roughness,
    out float3 outTangent
)
{
    outTangent = float3(0.0f, 0.0f, 0.0f);   // `prepareMaterialLayers` builds a tangent from `N` for a zero tangent.
    if (!hasMaterialAovSurface(packedAov))
    {
        return makeMaterialSlab(baseColor, metallic, roughness);
    }
    outTangent = getMaterialAovTangent(packedAov);
    return makeMaterialSlabFromTable(materialTable[getMaterialAovIndex(packedAov)], baseColor, metallic, roughness);
}
