// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Layered BSDF: one pixel is a short stack of closures, evaluated top-down.
//
//   clear coat   dielectric GGX interface (f0 = 4%), coverage `clearCoat`
//   sheen        "Charlie" fiber lobe, tint `sheenColor`
//   base slab    specular: GGX with multi-scatter compensation; one or two lobes (dual specular), optionally
//                anisotropic, with Schlick `f0` or a thin-film `f0` (`ThinFilm.hlsli`)
//                diffuse: Lambert, fed only the energy the specular interface lets through
//
// Layers combine with statistical operators, not by tracing rays through the stack (Belcour 2018):
//   - vertical: a slab on top reflects its directional albedo `E(V)`, so everything below is scaled by `1 - E(V)`; light
//     that crosses a rough coat spreads, so the coat's lobe variance is added to the base's.
//   - horizontal: two lobes mixed by weight `w` (dual specular) behave, for the environment and for the diffuse
//     coupling, like one lobe whose variance is the weighted mean of theirs (both lobes are centred on the mirror
//     direction, so the means agree and only the variances blend).
// Every albedo comes from the energy LUT (`EnergyConservation.hlsli`), so a white stack returns exactly the energy it
// receives (`FurnaceTest.hlsl` checks every closure).
//
// Usage: build a `MaterialSlab` (`makeMaterialSlab` + optional closures), `prepareMaterialLayers` once per pixel (all
// view-dependent work and LUT fetches), then `evaluateMaterialLayers` per light and `evaluateMaterialEnvironment`
// for image-based lighting.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/material/MaterialLayers.hlsli"`.

#pragma once

#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/material/EnergyConservation.hlsli"
#include "/Engine/RenderCore/material/ThinFilm.hlsli"

// Reflectance at normal incidence of the clear coat interface (a polyurethane-like dielectric, index ~1.5).
static const float kClearCoatF0 = 0.04f;

/// The closures of one pixel. `makeMaterialSlab` gives a plain metallic-roughness base with every optional closure off.
struct MaterialSlab
{
    float3 diffuseAlbedo;       // Lambert albedo of the base (`baseColor * (1 - metallic)`).
    float3 specularF0;          // Base specular reflectance at normal incidence.
    float roughness;            // Perceptual roughness of the primary specular lobe.
    float secondRoughness;      // Perceptual roughness of the second specular lobe (dual specular).
    float secondLobeWeight;     // Weight of the second lobe in `[0, 1]`; `0` is a single lobe.
    float anisotropy;           // `[-1, 1]`: stretches the primary lobe along the tangent (> 0) or bitangent (< 0).
    float clearCoat;            // Clear coat coverage in `[0, 1]`.
    float clearCoatRoughness;   // Perceptual roughness of the clear coat.
    float3 sheenColor;          // Sheen tint; black disables the sheen closure.
    float sheenRoughness;       // Perceptual sheen roughness.
    float thinFilmThickness;    // Thin-film thickness in nanometers; `0` disables the film.
    float thinFilmIor;          // Thin-film index of refraction.
    float thinFilmWeight;       // Film coverage in `[0, 1]`: blends the film `f0` over the plain one.
    float3 subsurfaceMeanFreePath;   // Per-channel mean free path (m); carried for the screen-space scatter pass.
    uint subsurfaceProfileId;        // Diffusion profile; carried, no shading effect in this library.
};

/// Pixel-constant state of a `MaterialSlab` seen from one view direction: the result of every LUT fetch and every
/// view-dependent term, computed once and reused by each light.
struct MaterialLayersContext
{
    MaterialSlab slab;
    float3 N;                       // Shading normal.
    float3 T;                       // Tangent (only anisotropy reads it).
    float3 B;                       // Bitangent.
    float NoV;
    float3 specularF0;              // Base `f0` after the thin film.
    float alphaT;                   // Primary lobe GGX alpha along the tangent.
    float alphaB;                   // Primary lobe GGX alpha along the bitangent.
    float secondAlpha;              // Second lobe GGX alpha.
    float effectiveRoughness;       // Perceptual roughness of the lobes merged horizontally.
    float3 primaryCompensation;     // Multi-scatter factor of the primary lobe.
    float3 secondCompensation;      // Multi-scatter factor of the second lobe.
    float3 specularAlbedo;          // Directional albedo of the specular lobes toward `V`.
    float3 diffuseAlbedo;           // Diffuse energy returned toward `V` under uniform light.
    float3 diffuseLightScale;       // Per-light diffuse factor before the light-side LUT term.
    float coatAlpha;
    float coatCompensation;
    float coatAlbedo;               // Energy the coat reflects toward `V` (coverage included).
    float coatAttenuation;          // Energy the coat lets through to the layers below.
    float sheenAlpha;
    float sheenAlbedo;              // Directional albedo of a white sheen lobe toward `V`.
    float sheenAttenuation;         // Energy the sheen lets through to the base.
};

/// Image-based lighting weights of a prepared stack: multiply each by its radiance and add.
struct MaterialEnvironmentResponse
{
    float3 diffuse;            // Times the diffuse irradiance (sky irradiance, probe GI).
    float3 specular;           // Times the prefiltered radiance at `specularRoughness`.
    float specularRoughness;   // Perceptual roughness of the merged base lobes.
    float coat;                // Times the prefiltered radiance at `coatRoughness`.
    float coatRoughness;
};

/// A metallic-roughness base slab with every optional closure off.
MaterialSlab makeMaterialSlab(float3 baseColor, float metallic, float roughness)
{
    MaterialSlab slab;
    slab.diffuseAlbedo = baseColor * (1.0f - metallic);
    slab.specularF0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), baseColor, metallic);
    slab.roughness = roughness;
    slab.secondRoughness = roughness;
    slab.secondLobeWeight = 0.0f;
    slab.anisotropy = 0.0f;
    slab.clearCoat = 0.0f;
    slab.clearCoatRoughness = 0.0f;
    slab.sheenColor = float3(0.0f, 0.0f, 0.0f);
    slab.sheenRoughness = 0.0f;
    slab.thinFilmThickness = 0.0f;
    slab.thinFilmIor = 1.5f;
    slab.thinFilmWeight = 1.0f;
    slab.subsurfaceMeanFreePath = float3(0.0f, 0.0f, 0.0f);
    slab.subsurfaceProfileId = 0u;
    return slab;
}

/// GGX alpha of a perceptual roughness.
float materialRoughnessToAlpha(float roughness)
{
    return max(roughness * roughness, kMinGgxAlpha);
}

/// Variance of a GGX lobe's projected spread (Belcour 2018): adds when layers stack and averages when lobes mix.
float materialAlphaToLobeVariance(float alpha)
{
    const float shaped = pow(clamp(alpha, kMinGgxAlpha, 0.999f), 1.1f);
    return shaped / (1.0f - shaped);
}

/// GGX alpha whose lobe variance is `variance` (inverse of `materialAlphaToLobeVariance`).
float materialLobeVarianceToAlpha(float variance)
{
    return pow(variance / (1.0f + variance), 1.0f / 1.1f);
}

/// Perceptual roughness of a base lobe seen through a rough coat of coverage `coat`: the coat's variance is added.
float widenRoughnessUnderCoat(float roughness, float coatRoughness, float coat)
{
    if (coat <= 0.0f)
    {
        return roughness;
    }
    const float variance = materialAlphaToLobeVariance(materialRoughnessToAlpha(roughness)) +
                           coat * materialAlphaToLobeVariance(materialRoughnessToAlpha(coatRoughness));
    return sqrt(materialLobeVarianceToAlpha(variance));
}

/// A unit tangent perpendicular to `N` with no seam (Duff et al. 2017); stands in when the mesh has no tangent.
float3 buildMaterialTangent(float3 N)
{
    const float signZ = (N.z >= 0.0f) ? 1.0f : -1.0f;
    const float a = -1.0f / (signZ + N.z);
    return float3(1.0f + signZ * N.x * N.x * a, signZ * N.x * N.y * a, -signZ * N.x);
}

/// Resolves every view-dependent term of `slab` for the view direction `V`.
/// `tangent` orients anisotropy; any vector works when `slab.anisotropy == 0`.
MaterialLayersContext prepareMaterialLayers(
    MaterialSlab slab, float3 N, float3 V, float3 tangent, Texture2DArray<float2> energyLut, SamplerState linearClamp
)
{
    MaterialLayersContext ctx;
    ctx.slab = slab;
    ctx.N = N;
    ctx.NoV = max(dot(N, V), 0.0001f);
    const float3 projectedTangent = tangent - N * dot(tangent, N);
    const float tangentLength = length(projectedTangent);
    ctx.T = (tangentLength > 0.0001f) ? projectedTangent / tangentLength : buildMaterialTangent(N);
    ctx.B = cross(N, ctx.T);

    // Clear coat (top layer).
    const float coat = saturate(slab.clearCoat);
    ctx.coatAlpha = materialRoughnessToAlpha(slab.clearCoatRoughness);
    ctx.coatCompensation = 1.0f;
    ctx.coatAlbedo = 0.0f;
    ctx.coatAttenuation = 1.0f;
    if (coat > 0.0f)
    {
        const float2 coatAb =
            sampleEnergyLut(energyLut, linearClamp, GP_ENERGY_LUT_LAYER_SPECULAR, ctx.NoV, slab.clearCoatRoughness);
        const float3 coatF0 = float3(kClearCoatF0, kClearCoatF0, kClearCoatF0);
        ctx.coatCompensation = getSpecularMultiScatterCompensation(coatAb, coatF0).x;
        ctx.coatAlbedo = coat * getSpecularDirectionalAlbedo(coatAb, coatF0).x;
        ctx.coatAttenuation = 1.0f - ctx.coatAlbedo;
    }

    // Sheen (between the coat and the base).
    const float sheenStrength = max(slab.sheenColor.r, max(slab.sheenColor.g, slab.sheenColor.b));
    ctx.sheenAlpha = sheenRoughnessToAlpha(slab.sheenRoughness);
    ctx.sheenAlbedo = 0.0f;
    ctx.sheenAttenuation = 1.0f;
    if (sheenStrength > 0.0f)
    {
        ctx.sheenAlbedo =
            sampleEnergyLut(energyLut, linearClamp, GP_ENERGY_LUT_LAYER_SHEEN, ctx.NoV, slab.sheenRoughness).x;
        ctx.sheenAttenuation = 1.0f - sheenStrength * ctx.sheenAlbedo;
    }

    // Base specular lobes, widened by the coat (vertical operator) and merged for lookups (horizontal operator).
    const float baseRoughness = widenRoughnessUnderCoat(slab.roughness, slab.clearCoatRoughness, coat);
    const float secondRoughness = widenRoughnessUnderCoat(slab.secondRoughness, slab.clearCoatRoughness, coat);
    const float alpha = materialRoughnessToAlpha(baseRoughness);
    const float anisotropy = clamp(slab.anisotropy, -1.0f, 1.0f);
    ctx.alphaT = max(alpha * (1.0f + anisotropy), kMinGgxAlpha);
    ctx.alphaB = max(alpha * (1.0f - anisotropy), kMinGgxAlpha);
    ctx.secondAlpha = materialRoughnessToAlpha(secondRoughness);
    const float secondWeight = saturate(slab.secondLobeWeight);
    ctx.effectiveRoughness = baseRoughness;
    if (secondWeight > 0.0f)
    {
        const float mixedVariance = lerp(
            materialAlphaToLobeVariance(alpha), materialAlphaToLobeVariance(ctx.secondAlpha), secondWeight
        );
        ctx.effectiveRoughness = sqrt(materialLobeVarianceToAlpha(mixedVariance));
    }

    // The film's view-angle reflectance becomes the slab's `f0`; Schlick's curve then keeps lobe and LUT consistent.
    ctx.specularF0 = slab.specularF0;
    if (slab.thinFilmThickness > 0.0f)
    {
        ctx.specularF0 = lerp(
            slab.specularF0,
            evaluateThinFilmReflectance(ctx.NoV, slab.thinFilmThickness, slab.thinFilmIor, slab.specularF0),
            saturate(slab.thinFilmWeight)
        );
    }

    // An anisotropic lobe's energy follows its roughness projected on the view azimuth (the alpha its masking `G1(V)`
    // uses); at normal incidence, with no azimuth, the two axes average geometrically.
    float primaryLutRoughness = baseRoughness;
    if (ctx.alphaT != ctx.alphaB)
    {
        const float viewT = dot(ctx.T, V);
        const float viewB = dot(ctx.B, V);
        const float azimuthLengthSq = viewT * viewT + viewB * viewB;
        const float projectedAlphaSq = (azimuthLengthSq > 1e-6f)
                                           ? (viewT * viewT * ctx.alphaT * ctx.alphaT +
                                              viewB * viewB * ctx.alphaB * ctx.alphaB) / azimuthLengthSq
                                           : ctx.alphaT * ctx.alphaB;
        primaryLutRoughness = sqrt(sqrt(projectedAlphaSq));
    }
    const float2 primaryAb =
        sampleEnergyLut(energyLut, linearClamp, GP_ENERGY_LUT_LAYER_SPECULAR, ctx.NoV, primaryLutRoughness);
    ctx.primaryCompensation = getSpecularMultiScatterCompensation(primaryAb, ctx.specularF0);
    ctx.specularAlbedo = getSpecularDirectionalAlbedo(primaryAb, ctx.specularF0);
    ctx.secondCompensation = ctx.primaryCompensation;
    if (secondWeight > 0.0f)
    {
        const float2 secondAb =
            sampleEnergyLut(energyLut, linearClamp, GP_ENERGY_LUT_LAYER_SPECULAR, ctx.NoV, secondRoughness);
        ctx.secondCompensation = getSpecularMultiScatterCompensation(secondAb, ctx.specularF0);
        ctx.specularAlbedo =
            lerp(ctx.specularAlbedo, getSpecularDirectionalAlbedo(secondAb, ctx.specularF0), secondWeight);
    }

    // Diffuse base: receives what the specular interface did not reflect. The light-side term (per light) is the LUT's
    // `1 - E_d(N.L)`, normalized by its hemispherical average so it integrates to one.
    const float diffuseAverage =
        sampleEnergyLut(energyLut, linearClamp, GP_ENERGY_LUT_LAYER_DIFFUSE, ctx.NoV, ctx.effectiveRoughness).y;
    ctx.diffuseAlbedo = slab.diffuseAlbedo * saturate(1.0f - ctx.specularAlbedo);
    ctx.diffuseLightScale = ctx.diffuseAlbedo / (kPi * max(diffuseAverage, 0.0001f));
    return ctx;
}

/// Reflected radiance toward `V` per unit irradiance from direction `L` (BSDF times `N.L`); zero below the horizon.
float3 evaluateMaterialLayers(
    MaterialLayersContext ctx, float3 V, float3 L, Texture2DArray<float2> energyLut, SamplerState linearClamp
)
{
    const float NoL = dot(ctx.N, L);
    if (NoL <= 0.0f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 H = normalize(V + L);
    const float NoH = saturate(dot(ctx.N, H));
    const float VoH = saturate(dot(V, H));
    const float NoV = ctx.NoV;

    // Base specular.
    float primaryLobe;
    if (ctx.alphaT != ctx.alphaB)
    {
        const float3 viewTbn = float3(dot(ctx.T, V), dot(ctx.B, V), NoV);
        const float3 lightTbn = float3(dot(ctx.T, L), dot(ctx.B, L), NoL);
        primaryLobe = distributionGGXAniso(dot(ctx.T, H), dot(ctx.B, H), NoH, ctx.alphaT, ctx.alphaB) *
                      visibilitySmithGGXCorrelatedAniso(viewTbn, lightTbn, ctx.alphaT, ctx.alphaB);
    }
    else
    {
        primaryLobe = distributionGGX(NoH, ctx.alphaT) * visibilitySmithGGXCorrelated(NoV, NoL, ctx.alphaT);
    }
    const float3 F = fresnelSchlick(VoH, ctx.specularF0);
    float3 specular = F * primaryLobe * ctx.primaryCompensation;
    const float secondWeight = saturate(ctx.slab.secondLobeWeight);
    if (secondWeight > 0.0f)
    {
        const float secondLobe =
            distributionGGX(NoH, ctx.secondAlpha) * visibilitySmithGGXCorrelated(NoV, NoL, ctx.secondAlpha);
        specular = lerp(specular, F * secondLobe * ctx.secondCompensation, secondWeight);
    }

    // Base diffuse, coupled to the specular interface on both the view and the light side.
    const float diffuseLight =
        sampleEnergyLut(energyLut, linearClamp, GP_ENERGY_LUT_LAYER_DIFFUSE, NoL, ctx.effectiveRoughness).x;
    float3 bsdf = specular + ctx.diffuseLightScale * diffuseLight;

    // Sheen over the base.
    if (ctx.sheenAlbedo > 0.0f)
    {
        const float sheenLobe = distributionCharlie(NoH, ctx.sheenAlpha) * visibilitySheen(NoV, NoL);
        bsdf = ctx.slab.sheenColor * sheenLobe + ctx.sheenAttenuation * bsdf;
    }

    // Clear coat over everything.
    if (ctx.coatAlbedo > 0.0f)
    {
        const float coatFresnel = fresnelSchlick(VoH, float3(kClearCoatF0, kClearCoatF0, kClearCoatF0)).x;
        const float coatLobe =
            distributionGGX(NoH, ctx.coatAlpha) * visibilitySmithGGXCorrelated(NoV, NoL, ctx.coatAlpha);
        bsdf = saturate(ctx.slab.clearCoat) * coatFresnel * coatLobe * ctx.coatCompensation +
               ctx.coatAttenuation * bsdf;
    }
    return bsdf * NoL;
}

/// Image-based lighting weights of a prepared stack, assuming radiance that varies slowly over each lobe (split sum).
MaterialEnvironmentResponse evaluateMaterialEnvironment(MaterialLayersContext ctx)
{
    MaterialEnvironmentResponse response;
    const float belowCoat = ctx.coatAttenuation;
    // Sheen is a wide lobe: like diffuse, it reflects the irradiance.
    response.diffuse =
        belowCoat * (ctx.sheenAttenuation * ctx.diffuseAlbedo + ctx.slab.sheenColor * ctx.sheenAlbedo);
    response.specular = belowCoat * ctx.sheenAttenuation * ctx.specularAlbedo;
    response.specularRoughness = ctx.effectiveRoughness;
    response.coat = ctx.coatAlbedo;
    response.coatRoughness = ctx.slab.clearCoatRoughness;
    return response;
}

// ---------------------------------------------------------------------------------------------------------------------
// Importance sampling (path tracers). One lobe is picked in proportion to the energy it returns toward `V` (the
// context's directional albedos), then sampled: VNDF for the coat and the specular lobes, cosine for diffuse and the
// wide sheen lobe. `getMaterialLayersPdf` is the matching one-sample mixture density, so
// `evaluateMaterialLayers / getMaterialLayersPdf` is an unbiased throughput for any lobe choice.
// ---------------------------------------------------------------------------------------------------------------------

/// Selection probabilities of the sampled lobe groups; they sum to one.
struct MaterialLobeProbabilities
{
    float coat;
    float specular;   // Primary and second lobe together (`slab.secondLobeWeight` splits them).
    float diffuse;    // Diffuse and sheen (both cosine-sampled).
};

/// Splits one sample among the lobes by the energy each returns toward `V`.
MaterialLobeProbabilities getMaterialLobeProbabilities(MaterialLayersContext ctx)
{
    const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);
    const float belowCoat = ctx.coatAttenuation;
    const float coat = ctx.coatAlbedo;
    const float specular = belowCoat * ctx.sheenAttenuation * dot(ctx.specularAlbedo, kLuminance);
    const float diffuse = belowCoat * (ctx.sheenAttenuation * dot(ctx.diffuseAlbedo, kLuminance) +
                                       dot(ctx.slab.sheenColor, kLuminance) * ctx.sheenAlbedo);
    const float total = coat + specular + diffuse;
    MaterialLobeProbabilities probabilities;
    if (total <= 0.0001f)
    {
        probabilities.coat = 0.0f;
        probabilities.specular = 0.0f;
        probabilities.diffuse = 1.0f;
        return probabilities;
    }
    probabilities.coat = coat / total;
    probabilities.specular = specular / total;
    probabilities.diffuse = diffuse / total;
    return probabilities;
}

/// Density of `L = reflect(-V, h)` when `h` is drawn from the GGX visible normals of `V` (all in the TBN frame).
float getVisibleNormalReflectionPdf(float3 viewTbn, float3 lightTbn, float alphaT, float alphaB)
{
    const float3 H = normalize(viewTbn + lightTbn);
    return smithG1GGXAniso(viewTbn, alphaT, alphaB) * distributionGGXAniso(H.x, H.y, H.z, alphaT, alphaB) /
           (4.0f * max(viewTbn.z, 0.0001f));
}

/// Solid-angle density with which `sampleMaterialLayers` picks `L`; `0` below the surface.
float getMaterialLayersPdf(MaterialLayersContext ctx, float3 V, float3 L)
{
    const float3 lightTbn = float3(dot(L, ctx.T), dot(L, ctx.B), dot(L, ctx.N));
    if (lightTbn.z <= 0.0f)
    {
        return 0.0f;
    }
    const float3 viewTbn = float3(dot(V, ctx.T), dot(V, ctx.B), ctx.NoV);
    const MaterialLobeProbabilities probabilities = getMaterialLobeProbabilities(ctx);
    const float secondWeight = saturate(ctx.slab.secondLobeWeight);

    float pdf = probabilities.diffuse * lightTbn.z / kPi;
    if (probabilities.specular > 0.0f)
    {
        const float primary = getVisibleNormalReflectionPdf(viewTbn, lightTbn, ctx.alphaT, ctx.alphaB);
        const float second = (secondWeight > 0.0f)
                                 ? getVisibleNormalReflectionPdf(viewTbn, lightTbn, ctx.secondAlpha, ctx.secondAlpha)
                                 : 0.0f;
        pdf += probabilities.specular * lerp(primary, second, secondWeight);
    }
    if (probabilities.coat > 0.0f)
    {
        pdf += probabilities.coat * getVisibleNormalReflectionPdf(viewTbn, lightTbn, ctx.coatAlpha, ctx.coatAlpha);
    }
    return pdf;
}

/// Draws a light direction from the closure stack. `u.x` picks the lobe, `u.yz` place the direction.
/// @return The world-space direction; `outPdf` is `getMaterialLayersPdf` of it, `0` when it falls below the surface.
float3 sampleMaterialLayers(MaterialLayersContext ctx, float3 V, float3 u, out float outPdf)
{
    const float3 viewTbn = float3(dot(V, ctx.T), dot(V, ctx.B), ctx.NoV);
    const MaterialLobeProbabilities probabilities = getMaterialLobeProbabilities(ctx);

    float3 lightTbn;
    if (u.x < probabilities.diffuse)
    {
        const float radius = sqrt(u.y);
        const float phi = 2.0f * kPi * u.z;
        lightTbn = float3(radius * cos(phi), radius * sin(phi), sqrt(saturate(1.0f - u.y)));
    }
    else
    {
        float alphaT = ctx.coatAlpha;
        float alphaB = ctx.coatAlpha;
        if (u.x < probabilities.diffuse + probabilities.specular)
        {
            // Reuse the lobe-selection remainder to pick the primary or second specular lobe.
            const float lobeU = (u.x - probabilities.diffuse) / max(probabilities.specular, 0.0001f);
            const bool useSecond = lobeU < saturate(ctx.slab.secondLobeWeight);
            alphaT = useSecond ? ctx.secondAlpha : ctx.alphaT;
            alphaB = useSecond ? ctx.secondAlpha : ctx.alphaB;
        }
        lightTbn = reflect(-viewTbn, sampleGGXVisibleNormal(viewTbn, alphaT, alphaB, u.yz));
    }

    const float3 L = normalize(lightTbn.x * ctx.T + lightTbn.y * ctx.B + lightTbn.z * ctx.N);
    outPdf = getMaterialLayersPdf(ctx, V, L);
    return L;
}
