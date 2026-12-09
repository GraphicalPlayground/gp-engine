// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// ReSTIR Direct Illumination (RND-1403):
//   - `mainDiInitialTemporalCS`: M-candidate RIS from `LightTree` Alias Table, optional visibility reuse
//     (`VK_KHR_ray_query`), and temporal reuse with Phase 9 motion vectors + depth/normal disocclusion rejection.
//   - `mainDiSpatialResolveCS`: Screen-space spatial reservoir reuse with pairwise MIS + final shadow ray shading.

#include "/Engine/Shaders/private/lighting/restir/RestirCommon.hlsli"

// Loose global struct: packed into `$Globals` (binding 0), the engine's parameter convention.
RestirParams gParams;
[[vk::binding(1, 0)]] StructuredBuffer<RestirSurface> gCurrSurfaces : register(t0);
[[vk::binding(2, 0)]] StructuredBuffer<RestirSurface> gPrevSurfaces : register(t1);
[[vk::binding(3, 0)]] StructuredBuffer<GpuLight> gAnalyticLights : register(t2);
[[vk::binding(4, 0)]] StructuredBuffer<EmissiveTriangle> gEmissiveTriangles : register(t3);
[[vk::binding(5, 0)]] StructuredBuffer<LightAliasEntry> gAliasTable : register(t4);
[[vk::binding(6, 0)]] StructuredBuffer<DiReservoir> gInReservoirs : register(t5);
[[vk::binding(7, 0)]] RWStructuredBuffer<DiReservoir> gOutReservoirs : register(u0);
[[vk::binding(8, 0)]] RWStructuredBuffer<float4> gOutRadiance : register(u1);

[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);

bool restirDiTraceVisibility(uint tlasIdx, float3 origin, float3 dir, float tMax)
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

[numthreads(8, 8, 1)]
void mainDiInitialTemporalCS(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= gParams.width || tid.y >= gParams.height)
    {
        return;
    }

    const uint pixelIdx = tid.y * gParams.width + tid.x;
    const RestirSurface currSurf = gCurrSurfaces[pixelIdx];
    if (currSurf.valid == 0u || gParams.emitterCount == 0u)
    {
        gOutReservoirs[pixelIdx] = diReservoirEmpty();
        return;
    }

    PtRngState rng = ptInitRng(pixelIdx, gParams.frameIndex, 0u, 1u);

    // 1. Initial RIS candidate generation via LightTree Alias Table.
    DiReservoir r = diReservoirEmpty();
    const uint candidateCount = max(gParams.initialCandidateCount, 1u);
    float3 chosenL = float3(0.0f, 1.0f, 0.0f);
    float chosenDist = 0.0f;

    for (uint c = 0u; c < candidateCount; ++c)
    {
        const LightSample ls = sampleLightAliasTable(gAliasTable, gParams.emitterCount, ptNextRand(rng));
        const float2 uv = ptNextRand2D(rng);
        float3 contrib;
        float3 L;
        float dist;
        const float pHat = restirEvalDiCandidate(
            currSurf,
            gParams.cameraPosition,
            ls.emitterIndex,
            ls.isEmissive,
            uv,
            gAnalyticLights,
            gEmissiveTriangles,
            contrib,
            L,
            dist
        );
        const float w = (ls.pdf > 1e-12f) ? (pHat / ls.pdf) : 0.0f;
        if (diReservoirUpdate(r, ls.emitterIndex, ls.isEmissive, uv, w, pHat, ptNextRand(rng)))
        {
            chosenL = L;
            chosenDist = dist;
        }
    }
    diReservoirFinalizeInitial(r);

    // 2. Visibility reuse: discard occluded initial winner before temporal/spatial propagation.
    if ((gParams.flags & kRestirFlagEnableVisibility) != 0u && r.W > 0.0f)
    {
        const float3 N = normalize(currSurf.worldNormal);
        if (!restirDiTraceVisibility(gParams.tlasIndex, currSurf.worldPosition + N * 1e-3f, chosenL, chosenDist))
        {
            r.W = 0.0f;
            r.weightSum = 0.0f;
        }
    }

    // 3. Temporal reuse via Phase 9 motion vectors + depth/normal disocclusion rejection.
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
                DiReservoir prevR = gInReservoirs[prevIdx];
                prevR.M = min(prevR.M, max(gParams.maxTemporalM, 1.0f));

                if (prevR.M > 0.0f)
                {
                    // Re-evaluate previous sample's target PDF at the current surface.
                    float3 prevContrib;
                    float3 prevL;
                    float prevDist;
                    const float pCurrOfPrev = restirEvalDiCandidate(
                        currSurf,
                        gParams.cameraPosition,
                        prevR.lightIndex,
                        prevR.flags,
                        prevR.uv,
                        gAnalyticLights,
                        gEmissiveTriangles,
                        prevContrib,
                        prevL,
                        prevDist
                    );

                    // Pairwise MIS between canonical (r) and temporal (prevR).
                    float mPrev = 0.5f;
                    float mCurr = 0.5f;
                    if ((gParams.flags & kRestirFlagEnableUnbiasedMis) != 0u)
                    {
                        float3 tmpC;
                        float3 tmpL;
                        float tmpD;
                        const float pPrevOfCurr = restirEvalDiCandidate(
                            prevSurf,
                            gParams.cameraPosition,
                            r.lightIndex,
                            r.flags,
                            r.uv,
                            gAnalyticLights,
                            gEmissiveTriangles,
                            tmpC,
                            tmpL,
                            tmpD
                        );
                        const float denomPrev = r.M * pCurrOfPrev + prevR.M * prevR.targetPdf;
                        mPrev = (denomPrev > 1e-12f) ? ((prevR.M * prevR.targetPdf) / denomPrev) : 0.0f;
                        const float denomCurr = r.M * r.targetPdf + prevR.M * pPrevOfCurr;
                        mCurr = (denomCurr > 1e-12f) ? ((r.M * r.targetPdf) / denomCurr) : 1.0f;
                    }
                    else
                    {
                        const float totalM = max(r.M + prevR.M, 1.0f);
                        mPrev = prevR.M / totalM;
                        mCurr = r.M / totalM;
                    }

                    DiReservoir combined = diReservoirEmpty();
                    const float wCurr = mCurr * r.targetPdf * r.W;
                    const float wPrev = mPrev * pCurrOfPrev * prevR.W;
                    diReservoirUpdate(combined, r.lightIndex, r.flags, r.uv, wCurr, r.targetPdf, ptNextRand(rng));
                    diReservoirUpdate(
                        combined, prevR.lightIndex, prevR.flags, prevR.uv, wPrev, pCurrOfPrev, ptNextRand(rng)
                    );
                    combined.M = min(r.M + prevR.M, max(gParams.maxTemporalM, 1.0f));
                    diReservoirFinalizeMis(combined);
                    r = combined;
                }
            }
        }
    }

    gOutReservoirs[pixelIdx] = r;
}

[numthreads(8, 8, 1)]
void mainDiSpatialResolveCS(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= gParams.width || tid.y >= gParams.height)
    {
        return;
    }

    const uint pixelIdx = tid.y * gParams.width + tid.x;
    const RestirSurface currSurf = gCurrSurfaces[pixelIdx];
    if (currSurf.valid == 0u || gParams.emitterCount == 0u)
    {
        gOutReservoirs[pixelIdx] = diReservoirEmpty();
        gOutRadiance[pixelIdx]   = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    PtRngState rng = ptInitRng(pixelIdx ^ 0x517CC1B7u, gParams.frameIndex, 1u, 2u);
    DiReservoir r0 = gInReservoirs[pixelIdx];
    DiReservoir combined = r0;

    if ((gParams.flags & kRestirFlagEnableSpatial) != 0u && gParams.spatialNeighborCount > 0u)
    {
        const uint maxNeighbors = min(gParams.spatialNeighborCount, 16u);
        uint neighborIndices[16];
        uint validCount = 0u;

        // 1. Gather valid, non-disoccluded spatial neighbors in screen-space disk.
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

        // 2. Pairwise MIS spatial combine (O(K), unbiased).
        if (validCount > 0u)
        {
            combined = diReservoirEmpty();
            const float invK = rcp(float(validCount));
            const float mCanonScaled = max(r0.M, 1.0f) * invK;
            float m0Accum = 0.0f;
            float mTotal = r0.M;

            for (uint i = 0u; i < validCount; ++i)
            {
                const uint nIdx = neighborIndices[i];
                const RestirSurface nSurf = gCurrSurfaces[nIdx];
                const DiReservoir rn = gInReservoirs[nIdx];
                if (rn.M <= 0.0f)
                {
                    m0Accum += invK;
                    continue;
                }

                float3 nContrib;
                float3 nL;
                float nDist;
                const float pCurrOfN = restirEvalDiCandidate(
                    currSurf,
                    gParams.cameraPosition,
                    rn.lightIndex,
                    rn.flags,
                    rn.uv,
                    gAnalyticLights,
                    gEmissiveTriangles,
                    nContrib,
                    nL,
                    nDist
                );

                float mi = invK;
                float m0i = invK;
                if ((gParams.flags & kRestirFlagEnableUnbiasedMis) != 0u)
                {
                    float3 tmpC;
                    float3 tmpL;
                    float tmpD;
                    const float pNOfCurr = restirEvalDiCandidate(
                        nSurf,
                        gParams.cameraPosition,
                        r0.lightIndex,
                        r0.flags,
                        r0.uv,
                        gAnalyticLights,
                        gEmissiveTriangles,
                        tmpC,
                        tmpL,
                        tmpD
                    );
                    const float denomI = mCanonScaled * pCurrOfN + rn.M * rn.targetPdf;
                    mi = (denomI > 1e-12f) ? (invK * (rn.M * rn.targetPdf) / denomI) : 0.0f;

                    const float denom0 = mCanonScaled * r0.targetPdf + rn.M * pNOfCurr;
                    m0i = (denom0 > 1e-12f) ? (invK * (mCanonScaled * r0.targetPdf) / denom0) : invK;
                }
                else
                {
                    const float pairM = max(mCanonScaled + rn.M, 1.0f);
                    mi  = invK * (rn.M / pairM);
                    m0i = invK * (mCanonScaled / pairM);
                }

                m0Accum += m0i;
                mTotal += rn.M;
                const float wi = mi * pCurrOfN * rn.W;
                diReservoirUpdate(combined, rn.lightIndex, rn.flags, rn.uv, wi, pCurrOfN, ptNextRand(rng));
            }

            const float w0 = m0Accum * r0.targetPdf * r0.W;
            diReservoirUpdate(combined, r0.lightIndex, r0.flags, r0.uv, w0, r0.targetPdf, ptNextRand(rng));
            combined.M = min(mTotal, max(gParams.maxTemporalM * 4.0f, 1.0f));
            diReservoirFinalizeMis(combined);
        }
    }

    // 3. Final shading + exact shadow ray via VK_KHR_ray_query.
    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    if (combined.lightIndex != kRestirInvalidLight && combined.W > 0.0f)
    {
        float3 contrib;
        float3 L;
        float dist;
        const float pHat = restirEvalDiCandidate(
            currSurf,
            gParams.cameraPosition,
            combined.lightIndex,
            combined.flags,
            combined.uv,
            gAnalyticLights,
            gEmissiveTriangles,
            contrib,
            L,
            dist
        );
        if (pHat > 1e-12f)
        {
            const float3 N = normalize(currSurf.worldNormal);
            if (restirDiTraceVisibility(gParams.tlasIndex, currSurf.worldPosition + N * 1e-3f, L, dist))
            {
                radiance = contrib * combined.W;
            }
            else
            {
                combined.W = 0.0f;
            }
        }
    }

    gOutReservoirs[pixelIdx] = combined;
    gOutRadiance[pixelIdx]   = float4(radiance, 1.0f);
}
