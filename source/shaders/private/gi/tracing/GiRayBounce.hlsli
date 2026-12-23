// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The light a GI ray brings back, shared by the probe and the reflection rays. Reads the bindings of the trace shader that
// includes it, after they are declared; that shader defines `kGiTlasIndex` and `kGiSceneCounts` (x: instances, y:
// materials).

#ifndef GP_GI_RAY_BOUNCE_HLSLI
#define GP_GI_RAY_BOUNCE_HLSLI

#include "/Engine/RenderCore/lighting/BRDF.hlsli"

/// True when the candidate triangle is there at this point: a leaf card is mostly holes.
/// shortcut: reads the alpha of the base color texture only; masks computed by a compiled material graph count as solid.
bool isGiCandidateSolid(RayQuery<RAY_FLAG_NONE> query)
{
    const uint instanceIndex = query.CandidateInstanceID() + query.CandidateGeometryIndex();
    if (instanceIndex >= kGiSceneCounts.x)
    {
        return true;
    }
    const SceneInstanceData instance = gInstanceData[instanceIndex];
    const GpuMaterial material = gMaterialTable[min(instance.materialIndex, kGiSceneCounts.y - 1u)];
    if ((material.textures2AndFlags.y & GP_MATERIAL_FLAG_ALPHA_MASKED) == 0u || material.textures0.x == 0xFFFFFFFFu)
    {
        return true;
    }
    const float2 uv = reconstructRayHitSurfaceBda(
        uGeometryPool, instance, gWorldFromLocal[instanceIndex], getCandidateRayHitPrimitiveIndex(query),
        query.CandidateTriangleBarycentrics(), false
    ).uv;
    const float alpha =
        gBindlessTextures[NonUniformResourceIndex(material.textures0.x)].SampleLevel(gLinearWrapSampler, uv, 0.0f).a;
    return alpha * material.baseColorFactor.a >= material.materialParams.z;
}

/// 1 when nothing solid lies within `maxDistance` of a hit along `direction`, else 0. `hitSide` is the normal of the
/// triangle on the side that was hit.
float traceGiVisibility(float3 hitPos, float3 hitSide, float3 direction, float maxDistance)
{
    RayDesc ray;
    ray.Origin = hitPos + hitSide * kGiRaySurfaceOffset;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = max(maxDistance, 0.01f);
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(
        gTLAS[NonUniformResourceIndex(kGiTlasIndex)], RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray
    );
    while (query.Proceed())
    {
        if (isGiCandidateSolid(query))
        {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    return (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 0.0f : 1.0f;
}

// Surfaces one path may visit. None is read from the last frame's screen: that shows its light as sent to the camera, blurred
// and without what was cut from it, and lost up to 15 % of the bounced light.
static const uint kGiMaxPathHits = 8u;

/// Sky or far ground a ray sees along `direction` when it leaves the scene; the two mean colors without a capture.
float3 sampleGiSky(float3 direction, float3 skyRadiance, float3 groundRadiance)
{
    if (uRayLightParams.w == 0u)
    {
        return (direction.y >= 0.0f) ? skyRadiance : groundRadiance;
    }
    const float2 uv = getIBLAtlasUV(octahedralEncode(direction), 0u, float(uRayLightParams.w));
    return min(gSkyIBL.SampleLevel(gLinearClampSampler, uv, 0.0f).rgb, uSunIrradiance.w);
}

/// Cosine-weighted direction around `normal`.
float3 sampleGiHitDirection(float3 normal, inout uint rng)
{
    const float cosTheta = 1.0f - 2.0f * nextGiRayRandom(rng);
    const float phi = 6.28318531f * nextGiRayRandom(rng);
    const float sinTheta = sqrt(saturate(1.0f - cosTheta * cosTheta));
    return normalize(normal * 1.0001f + float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta));
}

/// Color of a material texture at a ray hit, in linear light; white without one.
float3 sampleGiHitTexture(uint textureIndex, float2 uv, float mip)
{
    if (textureIndex == 0xFFFFFFFFu)
    {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const float3 texel =
        gBindlessTextures[NonUniformResourceIndex(textureIndex)].SampleLevel(gLinearWrapSampler, uv, mip).rgb;
    return pow(max(texel, 0.0f), 2.2f);
}

/// Smoothest surface a hit is lit as: sharper highlights are found by so few rays that they only flicker.
static const float kGiMinHitRoughness = 0.25f;

/// Material of a ray hit, as far as its reflection of light needs it.
struct GiHitMaterial
{
    float3 baseColor;
    float  metallic;
    float  roughness;
};

/// Reads the factors and textures of the material at a ray hit.
GiHitMaterial loadGiHitMaterial(GpuMaterial material, float2 uv, float mip)
{
    GiHitMaterial hit;
    hit.baseColor = material.baseColorFactor.rgb * sampleGiHitTexture(material.textures0.x, uv, mip);
    hit.metallic = material.materialParams.x;
    hit.roughness = material.materialParams.y;
    // Many scenes leave the factors at 1 and store the real values in the texture.
    if (material.textures0.y != 0xFFFFFFFFu)
    {
        const float2 roughnessMetallic = gBindlessTextures[NonUniformResourceIndex(material.textures0.y)]
                                             .SampleLevel(gLinearWrapSampler, uv, mip)
                                             .gb;
        hit.roughness *= roughnessMetallic.x;
        hit.metallic *= roughnessMetallic.y;
    }
    hit.metallic = saturate(hit.metallic);
    hit.roughness = clamp(hit.roughness, kGiMinHitRoughness, 1.0f);
    return hit;
}

/// Part of the light arriving from all around that a hit surface sends on: the diffuse base plus the specular reflection on
/// top, which for a metal is all of its color. shortcut: spreads the reflection evenly, so a mirror seen by a ray shows blurred surroundings; trace
/// its lobe when reflections of polished metal in other reflections matter.
float3 getGiHitAlbedo(float3 baseColor, float metallic)
{
    const float3 specular = lerp(float3(0.04f, 0.04f, 0.04f), baseColor, metallic);
    return saturate(baseColor * (1.0f - metallic) * (1.0f - specular) + specular);
}

/// Light a hit reflects toward `V` from the sun, one local light and one emitter. `hitSide` is the triangle's own normal on
/// the side that was hit.
float3 reflectGiHitLights(
    GiHitMaterial material, float3 hitPos, float3 hitNormal, float3 hitSide, float3 V, inout uint rng
)
{
    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    const float3 sunDir = normalize(uSunDirection.xyz);
    if (dot(hitNormal, sunDir) > 0.0f && any(uSunIrradiance.rgb > 0.0f))
    {
        radiance = evaluateBRDF(
                       hitNormal, V, sunDir, material.baseColor, material.metallic, material.roughness, uSunIrradiance.rgb
                   ) *
                   traceGiVisibility(hitPos, hitSide, sunDir, GP_GI_RAY_LENGTH);
    }
    GiLightReservoir localLight = makeGiLightReservoir();
    addGiLocalLightCandidates(localLight, gLights, uRayLightParams.x, uRayLightParams.y, hitPos, hitNormal, rng);
    addGiEmissiveCandidates(
        localLight, gEmissiveDraws, uRayLightParams.z, uGeometryPool, gInstanceData, gWorldFromLocal, gMaterialTable,
        gBindlessTextures, gLinearWrapSampler, hitPos, hitNormal, rng
    );
    if (localLight.weight > 0.0f)
    {
        // The reservoir's irradiance holds `N.L` already. The ray stops short of the emitter, which would otherwise shadow
        // itself.
        const float3 irradiance =
            resolveGiLightReservoir(localLight) / max(dot(hitNormal, localLight.L), 1e-4f);
        radiance += evaluateBRDF(
                        hitNormal, V, localLight.L, material.baseColor, material.metallic, material.roughness, irradiance
                    ) *
                    traceGiVisibility(hitPos, hitSide, localLight.L, localLight.distance * 0.999f - 0.01f);
    }
    // Rough metal also passes light on between its own facets, which the single-bounce lobe leaves out.
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), material.baseColor, material.metallic);
    const float lobeEnergy = envBRDFApprox(float3(1.0f, 1.0f, 1.0f), material.roughness, saturate(dot(hitNormal, V))).x;
    return radiance * (1.0f + f0 * (1.0f / clamp(lobeEnergy, 0.1f, 1.0f) - 1.0f));
}

/// Follows a ray from surface to surface until it leaves the scene or dies out. `mip` is the texture detail at the hits.
/// Returns false when the first ray hits nothing: `radiance` and `hitT` keep their values then.
bool traceGiPath(
    float3 origin, float3 direction, float mip,
    float3 skyRadiance, float3 groundRadiance, inout uint rng, inout float3 radiance, inout float hitT
)
{
    float3 gathered = float3(0.0f, 0.0f, 0.0f);
    float3 throughput = float3(1.0f, 1.0f, 1.0f);
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = GP_GI_RAY_LENGTH;
    for (uint hitIndex = 0u; hitIndex < kGiMaxPathHits; ++hitIndex)
    {
        RayQuery<RAY_FLAG_NONE> query;
        query.TraceRayInline(gTLAS[NonUniformResourceIndex(kGiTlasIndex)], RAY_FLAG_NONE, 0xFFu, ray);
        while (query.Proceed())
        {
            if (isGiCandidateSolid(query))
            {
                query.CommitNonOpaqueTriangleHit();
            }
        }
        const uint instanceIndex = query.CommittedInstanceID() + query.CommittedGeometryIndex();
        if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT || instanceIndex >= kGiSceneCounts.x)
        {
            if (hitIndex == 0u)
            {
                return false;
            }
            gathered += throughput * sampleGiSky(ray.Direction, skyRadiance, groundRadiance);
            break;
        }

        const RayHitSurface surface = reconstructRayHitSurfaceBda(
            uGeometryPool, gInstanceData[instanceIndex], gWorldFromLocal[instanceIndex],
            getCommittedRayHitPrimitiveIndex(query), query.CommittedTriangleBarycentrics(), false
        );
        const GpuMaterial material =
            gMaterialTable[(surface.materialIndex < kGiSceneCounts.y) ? surface.materialIndex : 0u];
        const bool isEmitter = any(material.emissiveOcclusion.xyz > 0.0f);
        if (hitIndex == 0u)
        {
            hitT = query.CommittedRayT();
        }
        const GiHitMaterial hitMaterial = loadGiHitMaterial(material, surface.uv, mip);
        // Light sampling at the surface before took the emitters that look small from there.
        if (isEmitter && (hitIndex == 0u || getGiEmitterSolidAngle(
                                                surface.geometricNormal, surface.worldArea, surface.worldPosition - ray.Origin
                                            ) >= kGiRayLargeEmitter))
        {
            gathered +=
                throughput * material.emissiveOcclusion.xyz * sampleGiHitTexture(material.textures1.x, surface.uv, mip);
        }

        const float3 normal = normalize(surface.worldNormal) *
                              ((dot(surface.worldNormal, ray.Direction) > 0.0f) ? -1.0f : 1.0f);
        const float3 side = surface.geometricNormal *
                            ((dot(surface.geometricNormal, ray.Direction) > 0.0f) ? -1.0f : 1.0f);
        gathered +=
            throughput * reflectGiHitLights(hitMaterial, surface.worldPosition, normal, side, -ray.Direction, rng);
        const float3 albedo = getGiHitAlbedo(hitMaterial.baseColor, hitMaterial.metallic);
        throughput *= albedo;

        // Dark surfaces rarely go on, and count more when they do: the mean stays right for fewer rays.
        const float survival = min(max(albedo.r, max(albedo.g, albedo.b)), 1.0f);
        if (nextGiRayRandom(rng) >= survival)
        {
            break;
        }
        throughput /= survival;
        ray.Origin = surface.worldPosition + side * kGiRaySurfaceOffset;
        ray.Direction = sampleGiHitDirection(normal, rng);
    }
    radiance = min(gathered, uSunIrradiance.w);
    return true;
}

#endif   // GP_GI_RAY_BOUNCE_HLSLI
