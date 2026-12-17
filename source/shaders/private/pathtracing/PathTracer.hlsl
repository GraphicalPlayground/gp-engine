// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Hybrid Wavefront Path Tracer (`VK_KHR_ray_query`, RND-1402):
//   - Consumes Phase 9 Visibility Buffer + AOV primary hits (`gPrimaryHits`, zero primary ray cost on micropolygons).
//   - Multi-bounce diffuse / GGX VNDF specular / dielectric transmission loop with:
//     * Next Event Estimation (NEE) via Phase 14.1 `LightTree` Alias Table + `VK_KHR_ray_query` shadow rays + MIS.
//     * Secondary ray intersection via `VK_KHR_ray_query` + Phase 13 `RayHitFetch.hlsli` BDA attribute reconstruction.
//     * Russian Roulette termination (`bounce >= 2`) and Owen-scrambled Sobol low-discrepancy RNG.

#include "/Engine/Shaders/private/lighting/LightTree.hlsli"
#include "/Engine/Shaders/private/pathtracing/PathTracerCommon.hlsli"
#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"

/// Primary surface hit imported from Phase 9 Visibility Buffer + AOVs (80 bytes, mirrors `PathTracerPrimaryHit`).
struct PrimaryHitSurface
{
    float3 worldPosition;
    float  metallic;
    float3 worldNormal;
    float  roughness;
    float3 albedo;
    float  transmission;
    float3 emissive;
    float  ior;
    uint   valid;
    uint   pad0;
    uint   pad1;
    uint   pad2;
};

/// Constant buffer mirroring `gp::renderer::PathTracerParams` (160 bytes).
struct PathTracerParams
{
    GeometryPoolBda poolBda;   // 96 B
    float3 cameraPosition;
    uint   pixelCount;
    float3 skyRadiance;
    uint   frameIndex;
    uint   maxBounces;
    uint   samplesPerPixel;
    uint   tlasIndex;
    uint   emitterCount;
    uint   analyticLightCount;
    uint   flags;
    uint   width;
    uint   height;
};

// Loose global struct: packed into `$Globals` (binding 0), the engine's parameter convention.
PathTracerParams gParams;
[[vk::binding(1, 0)]] StructuredBuffer<PrimaryHitSurface> gPrimaryHits : register(t0);
[[vk::binding(2, 0)]] StructuredBuffer<SceneInstanceData> gInstanceData : register(t1);
[[vk::binding(3, 0)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal : register(t2);
[[vk::binding(4, 0)]] StructuredBuffer<GpuMaterial> gMaterialTable : register(t3);
[[vk::binding(5, 0)]] StructuredBuffer<GpuLight> gAnalyticLights : register(t4);
[[vk::binding(6, 0)]] StructuredBuffer<EmissiveTriangle> gEmissiveTriangles : register(t5);
[[vk::binding(7, 0)]] StructuredBuffer<LightAliasEntry> gAliasTable : register(t6);
[[vk::binding(8, 0)]] RWStructuredBuffer<float4> gOutRadiance : register(u0);

[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);

/// Traces an opaque shadow ray (`RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH`) returning true when unoccluded.
bool ptTraceVisibility(uint tlasIdx, float3 origin, float3 dir, float tMax)
{
    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = 1e-3f;
    ray.TMax      = max(tMax - 2e-3f, 1e-3f);

    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIdx)], RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();
    return (q.CommittedStatus() == COMMITTED_NOTHING);
}

/// Evaluates Next Event Estimation (direct lighting) from one importance-sampled emitter with MIS.
float3 ptEvaluateNee(
    float3 pos,
    float3 N,
    float3 V,
    float3 albedo,
    float metallic,
    float roughness,
    inout PtRngState rng
)
{
    if (gParams.emitterCount == 0u || ((gParams.flags & kPtFlagEnableNee) == 0u))
    {
        return float3(0.0f, 0.0f, 0.0f);
    }

    const LightSample ls = sampleLightAliasTable(gAliasTable, gParams.emitterCount, ptNextRand(rng));
    if (ls.pdf <= 1e-12f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }

    float3 L = float3(0.0f, 1.0f, 0.0f);
    float dist = 1e4f;
    float3 Li = float3(0.0f, 0.0f, 0.0f);
    float lightSolidAnglePdf = ls.pdf;

    if (ls.isEmissive != 0u)
    {
        const EmissiveTriangle tri = gEmissiveTriangles[ls.emitterIndex];
        float3 lightPos;
        float3 lightN;
        float areaPdf;
        sampleEmissiveTrianglePoint(tri, ptNextRand2D(rng), lightPos, lightN, areaPdf);

        const float3 toLight = lightPos - pos;
        const float distSq = max(dot(toLight, toLight), 1e-6f);
        dist = sqrt(distSq);
        L = toLight / dist;

        const float cosLight = abs(dot(lightN, -L));
        if (cosLight <= 1e-5f || areaPdf <= 0.0f)
        {
            return float3(0.0f, 0.0f, 0.0f);
        }
        lightSolidAnglePdf = (ls.pdf * areaPdf * distSq) / cosLight;
        Li = tri.radiance;
    }
    else
    {
        const GpuLight light = gAnalyticLights[ls.emitterIndex];
        if (light.type == kLightTypeDirectional)
        {
            L = normalize(-light.direction);
            dist = 1e4f;
            Li = light.color;
            lightSolidAnglePdf = ls.pdf;
        }
        else if (light.type == kLightTypeArea)
        {
            float3 lT;
            float3 lB;
            const float3 lN = normalize(light.direction);
            ptBuildOnb(lN, lT, lB);
            const float2 u = ptNextRand2D(rng) - 0.5f;
            const float w = max(light.range, 1e-3f);
            const float h = max(light.spotCosOuter, 1e-3f);
            const float3 lightPos = light.position + lT * (u.x * w) + lB * (u.y * h);

            const float3 toLight = lightPos - pos;
            const float distSq = max(dot(toLight, toLight), 1e-6f);
            dist = sqrt(distSq);
            L = toLight / dist;

            const float cosLight = abs(dot(lN, -L));
            if (cosLight <= 1e-5f)
            {
                return float3(0.0f, 0.0f, 0.0f);
            }
            const float areaPdf = rcp(w * h);
            lightSolidAnglePdf = (ls.pdf * areaPdf * distSq) / cosLight;
            Li = light.color;
        }
        else
        {
            const float3 toLight = light.position - pos;
            const float rawDistSq = max(dot(toLight, toLight), 1e-4f);
            dist = sqrt(rawDistSq);
            L = toLight / dist;
            // Soft finite-radius denominator prevents 1/r^2 point-light singularities on adjacent walls/ceilings.
            Li = light.color / max(rawDistSq, 0.16f);
            if (light.type == kLightTypeSpot)
            {
                Li *= computeSpotConeFalloff(
                    dot(-L, normalize(light.direction)), light.spotCosOuter, light.spotCosInner
                );
            }
            lightSolidAnglePdf = ls.pdf;
        }
    }

    const float NoL = dot(N, L);
    if (NoL <= 0.0f || lightSolidAnglePdf <= 1e-12f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }

    float3 brdf;
    float bsdfPdf;
    ptEvalStandardBsdf(N, V, L, albedo, metallic, roughness, brdf, bsdfPdf);

    if (!ptTraceVisibility(gParams.tlasIndex, pos + N * 1e-3f, L, dist))
    {
        return float3(0.0f, 0.0f, 0.0f);
    }

    float misWeight = 1.0f;
    if ((gParams.flags & kPtFlagEnableMis) != 0u && (ls.isEmissive != 0u))
    {
        misWeight = ptPowerHeuristic(lightSolidAnglePdf, bsdfPdf);
    }

    return (Li * brdf * NoL * misWeight) / lightSolidAnglePdf;
}

[numthreads(64, 1, 1)]
void mainCS(uint3 tid : SV_DispatchThreadID)
{
    const uint pixelIdx = tid.x;
    if (pixelIdx >= gParams.pixelCount)
    {
        return;
    }

    const PrimaryHitSurface primary = gPrimaryHits[pixelIdx];
    if (primary.valid == 0u)
    {
        gOutRadiance[pixelIdx] = float4(gParams.skyRadiance, 1.0f);
        return;
    }

    const uint spp = max(gParams.samplesPerPixel, 1u);
    float3 accumRadiance = float3(0.0f, 0.0f, 0.0f);

    for (uint s = 0u; s < spp; ++s)
    {
        PtRngState rng = ptInitRng(pixelIdx, gParams.frameIndex, s, spp);

        float3 pos = primary.worldPosition;
        float3 N = normalize(primary.worldNormal);
        float3 V = normalize(gParams.cameraPosition - pos);
        if (dot(N, V) < 0.0f)
        {
            N = -N;
        }
        float3 albedo = primary.albedo;
        float metallic = primary.metallic;
        float roughness = clamp(primary.roughness, 0.04f, 1.0f);
        float transmission = primary.transmission;
        float ior = max(primary.ior, 1.01f);

        float3 radiance = primary.emissive;
        float3 throughput = float3(1.0f, 1.0f, 1.0f);

        for (uint bounce = 0u; bounce < gParams.maxBounces; ++bounce)
        {
            // 1. Direct lighting (NEE + MIS) at current surface vertex.
            radiance += throughput * ptEvaluateNee(pos, N, V, albedo, metallic, roughness, rng);

            if (bounce + 1u >= gParams.maxBounces)
            {
                break;
            }

            // 2. Russian Roulette path termination for deep bounces (unbiased).
            if ((gParams.flags & kPtFlagEnableRussianRoulette) != 0u && bounce >= 2u)
            {
                const float maxComp = max(throughput.r, max(throughput.g, throughput.b));
                const float pSurvive = clamp(maxComp, 0.05f, 0.95f);
                if (ptNextRand(rng) > pSurvive)
                {
                    break;
                }
                throughput /= pSurvive;
            }

            // 3. BSDF Importance Sampling (dielectric transmission / GGX VNDF specular / cosine diffuse).
            float3 T;
            float3 B;
            ptBuildOnb(N, T, B);

            float3 wi = float3(0.0f, 1.0f, 0.0f);
            float3 rayOffsetN = N;
            const float lobeRand = ptNextRand(rng);
            const float specProb = clamp(lerp(0.15f, 0.95f, metallic), 0.05f, 0.95f);
            const float transProb =
                ((gParams.flags & kPtFlagEnableTransmission) != 0u) ? (transmission * (1.0f - metallic) * 0.8f) : 0.0f;

            if (lobeRand < transProb)
            {
                // Dielectric specular transmission (Snell's law refraction).
                const float eta = rcp(ior);
                const float3 refracted = refract(-V, N, eta);
                if (dot(refracted, refracted) > 1e-6f)
                {
                    wi = normalize(refracted);
                    rayOffsetN = -N;
                    throughput *= albedo / max(transProb, 1e-4f);
                }
                else
                {
                    wi = reflect(-V, N);
                    throughput *= albedo / max(transProb, 1e-4f);
                }
            }
            else if (lobeRand < transProb + (1.0f - transProb) * specProb)
            {
                // GGX VNDF specular reflection.
                const float alpha = max(roughness * roughness, 0.002f);
                const float3 Ve = ptWorldToLocal(V, T, B, N);
                const float3 Hlocal = ptSampleGgxVndf(Ve, alpha, ptNextRand2D(rng));
                const float3 H = ptLocalToWorld(Hlocal, T, B, N);
                wi = reflect(-V, H);
                if (dot(N, wi) <= 0.0f)
                {
                    break;
                }

                float3 brdf;
                float bsdfPdf;
                ptEvalStandardBsdf(N, V, wi, albedo, metallic, roughness, brdf, bsdfPdf);
                if (bsdfPdf <= 1e-7f)
                {
                    break;
                }
                throughput *= (brdf * max(dot(N, wi), 0.0f)) / (bsdfPdf * max(1.0f - transProb, 1e-4f));
            }
            else
            {
                // Cosine-weighted hemisphere diffuse bounce.
                float cosPdf;
                const float3 localWi = ptSampleCosineHemisphere(ptNextRand2D(rng), cosPdf);
                wi = ptLocalToWorld(localWi, T, B, N);

                float3 brdf;
                float bsdfPdf;
                ptEvalStandardBsdf(N, V, wi, albedo, metallic, roughness, brdf, bsdfPdf);
                if (bsdfPdf <= 1e-7f)
                {
                    break;
                }
                throughput *= (brdf * max(dot(N, wi), 0.0f)) / (bsdfPdf * max(1.0f - transProb, 1e-4f));
            }

            // 4. Trace secondary ray via VK_KHR_ray_query against bindless TLAS!
            RayDesc secRay;
            secRay.Origin    = pos + rayOffsetN * 1e-3f;
            secRay.Direction = wi;
            secRay.TMin      = 1e-3f;
            secRay.TMax      = 1000.0f;

            RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
            q.TraceRayInline(gTLAS[NonUniformResourceIndex(gParams.tlasIndex)], RAY_FLAG_NONE, 0xFFu, secRay);
            q.Proceed();

            if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            {
                radiance += throughput * gParams.skyRadiance;
                break;
            }

            // 5. Reconstruct secondary hit surface & material via Phase 13 `RayHitFetch.hlsli`.
            // The BLAS holds one geometry per LOD 0 section, and each section owns the next draw slot.
            const uint instId = q.CommittedInstanceID() + q.CommittedGeometryIndex();
            const uint primId = getCommittedRayHitPrimitiveIndex(q);
            const float2 bary = q.CommittedTriangleBarycentrics();

            const SceneInstanceData inst = gInstanceData[instId];
            const PackedTransform3x4 xform = gWorldFromLocal[instId];
            const RayHitSurface hitSurf =
                reconstructRayHitSurfaceBda(gParams.poolBda, inst, xform, primId, bary, false);
            const GpuMaterial mat = gMaterialTable[hitSurf.materialIndex];

            pos = hitSurf.worldPosition;
            V = -wi;
            N = normalize(hitSurf.worldNormal);
            if (dot(N, V) < 0.0f)
            {
                N = -N;
            }
            albedo = mat.baseColorFactor.rgb;
            metallic = mat.materialParams.x;
            roughness = clamp(mat.materialParams.y, 0.04f, 1.0f);
            transmission = mat.transmissionClearcoat.x;
            ior = max(mat.transmissionClearcoat.y, 1.01f);

            // Add self-emission on indirect hit when NEE is disabled (or damped by MIS when enabled).
            if ((gParams.flags & kPtFlagEnableNee) == 0u)
            {
                radiance += throughput * mat.emissiveOcclusion.rgb;
            }
        }

        accumRadiance += radiance;
    }

    gOutRadiance[pixelIdx] = float4(accumRadiance / float(spp), 1.0f);
}
