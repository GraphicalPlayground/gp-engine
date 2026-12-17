// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// ReSTIR Global Illumination (RND-1403):
//   - `mainGiInitialTemporalCS`: traces 1 cosine-weighted secondary bounce ray (`VK_KHR_ray_query` + `RayHitFetch.hlsli`),
//     evaluates NEE via `LightTree` Alias Table at the secondary hit `x_s`, and performs temporal reservoir reuse with
//     Phase 9 motion vectors + depth/normal disocclusion rejection + geometric shift-mapping Jacobian.
//   - `mainGiSpatialResolveCS`: screen-space spatial GI reservoir reuse with Jacobian shift, pairwise MIS, and
//     `VK_KHR_ray_query` visibility validation between `x_v` and neighbor `x_s`.

#include "/Engine/Shaders/private/lighting/restir/RestirCommon.hlsli"

// Loose global struct: packed into `$Globals` (binding 0), the engine's parameter convention.
RestirParams gParams;
[[vk::binding(1, 0)]] StructuredBuffer<RestirSurface> gCurrSurfaces : register(t0);
[[vk::binding(2, 0)]] StructuredBuffer<RestirSurface> gPrevSurfaces : register(t1);
[[vk::binding(3, 0)]] StructuredBuffer<SceneInstanceData> gInstanceData : register(t2);
[[vk::binding(4, 0)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal : register(t3);
[[vk::binding(5, 0)]] StructuredBuffer<GpuMaterial> gMaterialTable : register(t4);
[[vk::binding(6, 0)]] StructuredBuffer<GpuLight> gAnalyticLights : register(t5);
[[vk::binding(7, 0)]] StructuredBuffer<EmissiveTriangle> gEmissiveTriangles : register(t6);
[[vk::binding(8, 0)]] StructuredBuffer<LightAliasEntry> gAliasTable : register(t7);
[[vk::binding(9, 0)]] StructuredBuffer<GiReservoir> gInGiReservoirs : register(t8);
[[vk::binding(10, 0)]] RWStructuredBuffer<GiReservoir> gOutGiReservoirs : register(u0);
[[vk::binding(11, 0)]] RWStructuredBuffer<float4> gOutRadiance : register(u1);

[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);

bool restirGiTraceVisibility(uint tlasIdx, float3 origin, float3 dir, float tMax)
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

/// Evaluates GI target PDF `p_hat = luminance(brdf * NoL * sampleRadiance)` for secondary hit `samplePos`.
float restirEvalGiTarget(
    RestirSurface surf,
    float3 cameraPos,
    float3 samplePos,
    float3 sampleRadiance,
    out float3 outContrib,
    out float3 outDir,
    out float outDist
)
{
    outContrib = float3(0.0f, 0.0f, 0.0f);
    outDir     = float3(0.0f, 1.0f, 0.0f);
    outDist    = 0.0f;

    if (surf.valid == 0u)
    {
        return 0.0f;
    }

    const float3 toSample = samplePos - surf.worldPosition;
    const float distSq = dot(toSample, toSample);
    if (distSq <= 1e-6f)
    {
        return 0.0f;
    }
    outDist = sqrt(distSq);
    outDir  = toSample / outDist;

    float3 N = normalize(surf.worldNormal);
    const float3 V = normalize(cameraPos - surf.worldPosition);
    if (dot(N, V) < 0.0f)
    {
        N = -N;
    }

    const float NoL = dot(N, outDir);
    if (NoL <= 0.0f)
    {
        return 0.0f;
    }

    float3 brdf;
    float bsdfPdf;
    ptEvalStandardBsdf(N, V, outDir, surf.albedo, surf.metallic, clamp(surf.roughness, 0.04f, 1.0f), brdf, bsdfPdf);
    outContrib = brdf * NoL * sampleRadiance;
    return restirLuminance(outContrib);
}

[numthreads(8, 8, 1)]
void mainGiInitialTemporalCS(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= gParams.width || tid.y >= gParams.height)
    {
        return;
    }

    const uint pixelIdx = tid.y * gParams.width + tid.x;
    const RestirSurface currSurf = gCurrSurfaces[pixelIdx];
    if (currSurf.valid == 0u)
    {
        gOutGiReservoirs[pixelIdx] = giReservoirEmpty();
        return;
    }

    PtRngState rng = ptInitRng(pixelIdx ^ 0x9E3779B9u, gParams.frameIndex, 0u, 1u);

    // 1. Trace 1 cosine-weighted secondary bounce ray from Phase 9 primary surface.
    float3 N = normalize(currSurf.worldNormal);
    const float3 V = normalize(gParams.cameraPosition - currSurf.worldPosition);
    if (dot(N, V) < 0.0f)
    {
        N = -N;
    }
    float3 T;
    float3 B;
    ptBuildOnb(N, T, B);

    float cosPdf;
    const float3 localWi = ptSampleCosineHemisphere(ptNextRand2D(rng), cosPdf);
    const float3 wi = ptLocalToWorld(localWi, T, B, N);

    GiReservoir r = giReservoirEmpty();
    r.M = 1.0f;

    RayDesc secRay;
    secRay.Origin    = currSurf.worldPosition + N * 1e-3f;
    secRay.Direction = wi;
    secRay.TMin      = 1e-3f;
    secRay.TMax      = 1000.0f;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(gTLAS[NonUniformResourceIndex(gParams.tlasIndex)], RAY_FLAG_NONE, 0xFFu, secRay);
    q.Proceed();

    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT && cosPdf > 1e-7f)
    {
        // The BLAS holds one geometry per LOD 0 section, and each section owns the next draw slot.
        const uint instId = q.CommittedInstanceID() + q.CommittedGeometryIndex();
        const uint primId = getCommittedRayHitPrimitiveIndex(q);
        const float2 bary = q.CommittedTriangleBarycentrics();

        const SceneInstanceData inst = gInstanceData[instId];
        const PackedTransform3x4 xform = gWorldFromLocal[instId];
        const RayHitSurface hitSurf =
            reconstructRayHitSurfaceBda(gParams.poolBda, inst, xform, primId, bary, false);
        const GpuMaterial mat = gMaterialTable[hitSurf.materialIndex];

        float3 hitN = normalize(hitSurf.worldNormal);
        if (dot(hitN, -wi) < 0.0f)
        {
            hitN = -hitN;
        }

        // Evaluate outgoing radiance L_o(x_s -> x_v) via 1-sample LightTree NEE + emissive.
        float3 Lo = mat.emissiveOcclusion.rgb;
        if (gParams.emitterCount > 0u)
        {
            RestirSurface secSurf;
            secSurf.worldPosition = hitSurf.worldPosition;
            secSurf.linearDepth   = 1.0f;
            secSurf.worldNormal   = hitN;
            secSurf.roughness     = clamp(mat.materialParams.y, 0.04f, 1.0f);
            secSurf.albedo        = mat.baseColorFactor.rgb;
            secSurf.metallic      = mat.materialParams.x;
            secSurf.motionVector  = float2(0.0f, 0.0f);
            secSurf.valid         = 1u;
            secSurf.pad0          = 0u;

            const LightSample ls = sampleLightAliasTable(gAliasTable, gParams.emitterCount, ptNextRand(rng));
            float3 neeContrib;
            float3 neeL;
            float neeDist;
            const float neePdf = restirEvalDiCandidate(
                secSurf,
                currSurf.worldPosition,
                ls.emitterIndex,
                ls.isEmissive,
                ptNextRand2D(rng),
                gAnalyticLights,
                gEmissiveTriangles,
                neeContrib,
                neeL,
                neeDist
            );
            if (neePdf > 1e-12f && ls.pdf > 1e-12f)
            {
                if (restirGiTraceVisibility(gParams.tlasIndex, hitSurf.worldPosition + hitN * 1e-3f, neeL, neeDist))
                {
                    Lo += neeContrib / ls.pdf;
                }
            }
        }

        float3 giContrib;
        float3 giDir;
        float giDist;
        const float pHat = restirEvalGiTarget(
            currSurf, gParams.cameraPosition, hitSurf.worldPosition, Lo, giContrib, giDir, giDist
        );
        r.visiblePos   = currSurf.worldPosition;
        r.samplePos    = hitSurf.worldPosition;
        r.sampleNormal = hitN;
        r.radiance     = Lo;
        r.targetPdf    = pHat;
        r.weightSum    = pHat / cosPdf;
        r.W            = (pHat > 1e-12f) ? rcp(cosPdf) : 0.0f;
    }

    // 2. Temporal GI reuse via Phase 9 motion vectors + disocclusion rejection + Jacobian shift.
    if ((gParams.flags & kRestirFlagEnableTemporal) != 0u && gParams.hasPreviousFrame != 0u)
    {
        const float2 currUv = (float2(tid.xy) + 0.5f) / float2(gParams.width, gParams.height);
        const float2 prevUv = currUv + currSurf.motionVector;
        const int2 prevPix = int2(floor(prevUv * float2(gParams.width, gParams.height)));

        if (prevPix.x >= 0 && prevPix.y >= 0 && prevPix.x < int(gParams.width) && prevPix.y < int(gParams.height))
        {
            const uint prevIdx = uint(prevPix.y) * gParams.width + uint(prevPix.x);
            const RestirSurface prevSurf = gPrevSurfaces[prevIdx];
            if (restirIsSurfaceCompatible(currSurf, prevSurf, gParams.depthThreshold, gParams.normalThreshold))
            {
                GiReservoir prevR = gInGiReservoirs[prevIdx];
                prevR.M = min(prevR.M, max(gParams.maxTemporalM, 1.0f));
                if (prevR.M > 0.0f)
                {
                    float3 tmpC;
                    float3 tmpD;
                    float tmpDist;
                    const float pCurrOfPrev = restirEvalGiTarget(
                        currSurf, gParams.cameraPosition, prevR.samplePos, prevR.radiance, tmpC, tmpD, tmpDist
                    );
                    float jac = 1.0f;
                    if ((gParams.flags & kRestirFlagEnableJacobian) != 0u && pCurrOfPrev > 0.0f)
                    {
                        jac = restirComputeGiJacobian(
                            currSurf.worldPosition, prevR.visiblePos, prevR.samplePos, prevR.sampleNormal
                        );
                    }

                    const float totalM = max(r.M + prevR.M, 1.0f);
                    const float mCurr = r.M / totalM;
                    const float mPrev = prevR.M / totalM;

                    GiReservoir combined = giReservoirEmpty();
                    giReservoirUpdate(
                        combined,
                        currSurf.worldPosition,
                        r.samplePos,
                        r.sampleNormal,
                        r.radiance,
                        mCurr * r.targetPdf * r.W,
                        r.targetPdf,
                        ptNextRand(rng)
                    );
                    giReservoirUpdate(
                        combined,
                        currSurf.worldPosition,
                        prevR.samplePos,
                        prevR.sampleNormal,
                        prevR.radiance,
                        mPrev * pCurrOfPrev * (prevR.W * jac),
                        pCurrOfPrev,
                        ptNextRand(rng)
                    );
                    combined.M = min(r.M + prevR.M, max(gParams.maxTemporalM, 1.0f));
                    giReservoirFinalizeMis(combined);
                    r = combined;
                }
            }
        }
    }

    gOutGiReservoirs[pixelIdx] = r;
}

[numthreads(8, 8, 1)]
void mainGiSpatialResolveCS(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= gParams.width || tid.y >= gParams.height)
    {
        return;
    }

    const uint pixelIdx = tid.y * gParams.width + tid.x;
    const RestirSurface currSurf = gCurrSurfaces[pixelIdx];
    if (currSurf.valid == 0u)
    {
        gOutGiReservoirs[pixelIdx] = giReservoirEmpty();
        gOutRadiance[pixelIdx]     = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    PtRngState rng = ptInitRng(pixelIdx ^ 0x6C8E9CF5u, gParams.frameIndex, 1u, 2u);
    GiReservoir r0 = gInGiReservoirs[pixelIdx];
    GiReservoir combined = r0;

    if ((gParams.flags & kRestirFlagEnableSpatial) != 0u && gParams.spatialNeighborCount > 0u)
    {
        const uint maxNeighbors = min(gParams.spatialNeighborCount, 16u);
        uint neighborIndices[16];
        uint validCount = 0u;

        for (uint n = 0u; n < maxNeighbors; ++n)
        {
            const float2 u = ptNextRand2D(rng);
            const float radius = sqrt(u.x) * gParams.spatialRadius;
            const float angle = kPtTwoPi * u.y;
            const int2 offset = int2(round(float2(cos(angle), sin(angle)) * radius));
            const int2 nPix = int2(tid.xy) + offset;
            if (nPix.x < 0 || nPix.y < 0 || nPix.x >= int(gParams.width) || nPix.y >= int(gParams.height))
            {
                continue;
            }
            if (nPix.x == int(tid.x) && nPix.y == int(tid.y))
            {
                continue;
            }
            const uint nIdx = uint(nPix.y) * gParams.width + uint(nPix.x);
            const RestirSurface nSurf = gCurrSurfaces[nIdx];
            if (!restirIsSurfaceCompatible(currSurf, nSurf, gParams.depthThreshold, gParams.normalThreshold))
            {
                continue;
            }
            neighborIndices[validCount] = nIdx;
            validCount += 1u;
        }

        if (validCount > 0u)
        {
            combined = giReservoirEmpty();
            const float invK = rcp(float(validCount));
            const float mCanonScaled = max(r0.M, 1.0f) * invK;
            float m0Accum = 0.0f;
            float mTotal = r0.M;

            for (uint i = 0u; i < validCount; ++i)
            {
                const uint nIdx = neighborIndices[i];
                const GiReservoir rn = gInGiReservoirs[nIdx];
                if (rn.M <= 0.0f)
                {
                    m0Accum += invK;
                    continue;
                }

                float3 tmpC;
                float3 nDir;
                float nDist;
                float pCurrOfN = restirEvalGiTarget(
                    currSurf, gParams.cameraPosition, rn.samplePos, rn.radiance, tmpC, nDir, nDist
                );
                float jac = 1.0f;
                if ((gParams.flags & kRestirFlagEnableJacobian) != 0u && pCurrOfN > 0.0f)
                {
                    jac = restirComputeGiJacobian(
                        currSurf.worldPosition, rn.visiblePos, rn.samplePos, rn.sampleNormal
                    );
                }

                // Validate visibility between current visible point and neighbor's secondary hit point.
                if (pCurrOfN > 0.0f && jac > 0.0f && (gParams.flags & kRestirFlagEnableVisibility) != 0u)
                {
                    const float3 N = normalize(currSurf.worldNormal);
                    if (!restirGiTraceVisibility(gParams.tlasIndex, currSurf.worldPosition + N * 1e-3f, nDir, nDist))
                    {
                        pCurrOfN = 0.0f;
                    }
                }

                const float pairM = max(mCanonScaled + rn.M, 1.0f);
                const float mi = invK * (rn.M / pairM);
                const float m0i = invK * (mCanonScaled / pairM);
                m0Accum += m0i;
                mTotal += rn.M;

                giReservoirUpdate(
                    combined,
                    currSurf.worldPosition,
                    rn.samplePos,
                    rn.sampleNormal,
                    rn.radiance,
                    mi * pCurrOfN * (rn.W * jac),
                    pCurrOfN,
                    ptNextRand(rng)
                );
            }

            giReservoirUpdate(
                combined,
                currSurf.worldPosition,
                r0.samplePos,
                r0.sampleNormal,
                r0.radiance,
                m0Accum * r0.targetPdf * r0.W,
                r0.targetPdf,
                ptNextRand(rng)
            );
            combined.M = min(mTotal, max(gParams.maxTemporalM * 4.0f, 1.0f));
            giReservoirFinalizeMis(combined);
        }
    }

    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    if (combined.W > 0.0f && combined.targetPdf > 1e-12f)
    {
        float3 giContrib;
        float3 giDir;
        float giDist;
        const float pHat = restirEvalGiTarget(
            currSurf, gParams.cameraPosition, combined.samplePos, combined.radiance, giContrib, giDir, giDist
        );
        if (pHat > 1e-12f)
        {
            radiance = giContrib * combined.W;
        }
    }

    gOutGiReservoirs[pixelIdx] = combined;
    gOutRadiance[pixelIdx]     = float4(radiance, 1.0f);
}
