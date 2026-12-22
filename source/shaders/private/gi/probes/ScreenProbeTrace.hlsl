// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Screen Probe Tracing with BRDF x Lighting Importance Sampling.
// Each 8x8 threadgroup traces 64 octahedral directions for one uniform screen probe.
// Uses previous-frame probe radiance to construct a structured BRDF x lighting PDF,
// marches screen-space depth (HZB/depth) to gather near-field bounce radiance, and falls back to sky radiance.

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/gi/probes/ScreenProbeCommon.hlsli"
#include "/Engine/Shaders/private/gi/radiancecache/RadianceCacheCommon.hlsli"
#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"
#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"
#if defined(GP_GI_ENABLE_HWRT)
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"
#else
#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"
#endif

float4x4 uViewProj;
float4x4 uInvViewProj;
float4x4 uPrevViewProj;
uint4 uScreenAndGridDims;   // xy = screen width/height, zw = probesX/probesY
uint4 uTraceAndFrame;       // x = frameIndex, y = maxSteps, z = hasPrevAtlas, w = tlasIndex (0xFFFFFFFF if none)
float4 uSkyAndRayParams;    // xyz = sky radiance, w = maxTraceDistance
float4 uSunDirection;       // xyz = unit sun direction, w = unused
float4 uSunIrradiance;      // rgb = sun illuminance at the camera, w = unused
uint4 uSceneCountsAndRc;    // x = instanceCount, y = materialCount, z = hasRadianceCache, w = reserved
GeometryPoolBda uGeometryPool;
RadianceCacheParamsGpu uRadianceCache;
uint4 uSdfAndScParams;      // x = sdfLevelCount, y = surfaceCacheCardCount, z = sdfMaxSteps, w = reserved
Clipmap3DLevelParams uSdfLevels[GP_CLIPMAP_3D_MAX_LEVELS];

[[vk::binding(1)]] StructuredBuffer<ScreenProbeHeaderGpu> gUniformProbes;
[[vk::binding(2)]] Texture2D<float> gSceneDepth;
[[vk::binding(3)]] Texture2D<float4> gSceneColorPrev;
[[vk::binding(4)]] Texture2D<float4> gPrevProbeAtlas;
[[vk::binding(5)]] Texture2D<float4> gRadianceCacheAtlas;
[[vk::binding(6)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gProbeRadianceAtlas;
#if defined(GP_GI_ENABLE_HWRT)
[[vk::binding(7)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(8)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(9)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];
[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);
#endif
[[vk::binding(10)]] SamplerState gLinearClampSampler;
[[vk::binding(11)]] Texture3D<float> gGlobalSdfVolume;
[[vk::binding(12)]] StructuredBuffer<SurfaceCacheCardGpu> gSurfaceCacheCards;
[[vk::binding(13)]] Texture2D<float4> gSurfaceCacheFinalLighting;
[[vk::binding(14)]] SamplerState gLinearWrapSampler;

groupshared float gs_cellPdf[GP_SCREEN_PROBE_OCT_RES * GP_SCREEN_PROBE_OCT_RES];
groupshared float gs_totalPdf;

[numthreads(GP_SCREEN_PROBE_OCT_RES, GP_SCREEN_PROBE_OCT_RES, 1)]
void traceProbesCS(uint3 groupId : SV_GroupID, uint3 localId : SV_GroupThreadID)
{
    const uint2 probeCoord = groupId.xy;
    if (probeCoord.x >= uScreenAndGridDims.z || probeCoord.y >= uScreenAndGridDims.w)
    {
        return;
    }

    const uint2 atlasCoord = probeCoord * GP_SCREEN_PROBE_OCT_RES + localId.xy;
    const uint probeIndex = probeCoord.y * uScreenAndGridDims.z + probeCoord.x;
    const ScreenProbeHeaderGpu probe = gUniformProbes[probeIndex];

    if (probe.worldPosAndDepth.w <= 1e-6f)
    {
        gProbeRadianceAtlas[atlasCoord] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float3 origin = probe.worldPosAndDepth.xyz;
    const float3 surfaceNormal = normalize(probe.normalAndPackedCoord.xyz);
    const uint localIdx = localId.y * GP_SCREEN_PROBE_OCT_RES + localId.x;

    // Step 1: Build BRDF x lighting PDF across the 8x8 octahedral probe hemisphere.
    const float2 cellCenterUv = (float2(localId.xy) + 0.5f) / float(GP_SCREEN_PROBE_OCT_RES);
    const float3 baseDir = screenProbeOctDecode(cellCenterUv);
    float3 prevRad = float3(0.0f, 0.0f, 0.0f);
    if (uTraceAndFrame.z != 0u)
    {
        prevRad = gPrevProbeAtlas.Load(int3(atlasCoord, 0)).rgb;
    }
    gs_cellPdf[localIdx] = computeBrdfLightingPdf(baseDir, surfaceNormal, prevRad);
    GroupMemoryBarrierWithGroupSync();

    if (localIdx == 0u)
    {
        float sum = 0.0f;
        for (uint i = 0u; i < GP_SCREEN_PROBE_OCT_RES * GP_SCREEN_PROBE_OCT_RES; ++i)
        {
            sum += gs_cellPdf[i];
        }
        gs_totalPdf = max(sum, 1e-4f);
    }
    GroupMemoryBarrierWithGroupSync();

    // Stratified jitter inside this octahedral cell; skip below-horizon directions.
    const float jx = screenProbeHash(uint3(atlasCoord, uTraceAndFrame.x * 2u));
    const float jy = screenProbeHash(uint3(atlasCoord, uTraceAndFrame.x * 2u + 1u));
    const float2 jitteredUv = (float2(localId.xy) + float2(jx, jy)) / float(GP_SCREEN_PROBE_OCT_RES);
    const float3 rayDir = screenProbeOctDecode(jitteredUv);

    if (dot(rayDir, surfaceNormal) <= 0.0f)
    {
        gProbeRadianceAtlas[atlasCoord] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    // Step 2: Screen-space depth march along rayDir from probe origin.
    const uint maxSteps = max(uTraceAndFrame.y, 8u);
    const float maxDist = max(uSkyAndRayParams.w, 1.0f);
    const float3 rayStart = origin + surfaceNormal * 0.05f;
    const float2 screenSize = float2(uScreenAndGridDims.xy);

    bool hit = false;
    float hitT = maxDist;
    float3 radiance = uSkyAndRayParams.xyz;

    for (uint step = 1u; step <= maxSteps; ++step)
    {
        const float fracT = (float(step) - 0.5f + 0.5f * jx) / float(maxSteps);
        const float t = maxDist * (fracT * fracT);
        const float3 samplePos = rayStart + rayDir * t;

        const float4 clip = mul(uViewProj, float4(samplePos, 1.0f));
        if (clip.w <= 1e-5f)
        {
            break;
        }
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        if (any(uv < 0.0f) || any(uv >= 1.0f))
        {
            break;
        }

        const int2 tapPixel = clamp(int2(uv * screenSize), int2(0, 0), int2(uScreenAndGridDims.xy) - 1);
        const float sceneDepth = gSceneDepth.Load(int3(tapPixel, 0));
        if (sceneDepth <= 1e-6f)
        {
            continue;
        }

        // Reverse-Z: larger depth is closer to camera. Hit if ray depth is behind sceneDepth within thickness band.
        const float depthDelta = sceneDepth - ndc.z;
        const float thickness = max(0.002f, sceneDepth * 0.08f);
        if (depthDelta > 0.0f && depthDelta < thickness)
        {
            // Reproject hit point into previous frame's screen space so moving-camera SSR samples exact history.
            const float4 prevClip = mul(uPrevViewProj, float4(samplePos, 1.0f));
            if (prevClip.w > 1e-5f)
            {
                const float2 prevNdc = prevClip.xy / prevClip.w;
                const float2 prevUv = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
                if (all(prevUv >= 0.0f) && all(prevUv < 1.0f))
                {
                    const int2 prevPx = clamp(int2(prevUv * screenSize), int2(0, 0), int2(uScreenAndGridDims.xy) - 1);
                    radiance = min(gSceneColorPrev.Load(int3(prevPx, 0)).rgb, float3(8.0f, 8.0f, 8.0f));
                    hitT = t;
                    hit = true;
                }
            }
            break;
        }
    }

#if defined(GP_GI_ENABLE_HWRT)
    // Off-screen world-space fallback via inline hardware RayQuery against the live TLAS + RayHitFetch.
    if (!hit && uTraceAndFrame.w != 0xFFFFFFFFu && uSceneCountsAndRc.x > 0u)
    {
        RayDesc rtRay;
        rtRay.Origin = rayStart;
        rtRay.Direction = rayDir;
        rtRay.TMin = 0.05f;
        rtRay.TMax = maxDist;

        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(gTLAS[NonUniformResourceIndex(uTraceAndFrame.w)], RAY_FLAG_NONE, 0xFFu, rtRay);
        q.Proceed();
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
            const uint instIdx = q.CommittedInstanceID() + q.CommittedGeometryIndex();
            if (instIdx < uSceneCountsAndRc.x)
            {
                const SceneInstanceData inst = gInstanceData[instIdx];
                const PackedTransform3x4 xform = gWorldFromLocal[instIdx];
                const RayHitSurface hitSurf = reconstructRayHitSurfaceBda(
                    uGeometryPool, inst, xform, getCommittedRayHitPrimitiveIndex(q), q.CommittedTriangleBarycentrics(), false
                );
                const uint matIdx = (hitSurf.materialIndex < uSceneCountsAndRc.y) ? hitSurf.materialIndex : 0u;
                const GpuMaterial mat = gMaterialTable[matIdx];
                float3 hitN = normalize(hitSurf.worldNormal);
                if (dot(hitN, -rayDir) < 0.0f)
                {
                    hitN = -hitN;
                }
                float3 baseCol = mat.baseColorFactor.rgb;
                if (mat.textures0.x != 0xFFFFFFFFu)
                {
                    const float3 texRgb = gBindlessTextures[NonUniformResourceIndex(mat.textures0.x)]
                                              .SampleLevel(gLinearClampSampler, hitSurf.uv, 2.0f)
                                              .rgb;
                    baseCol *= pow(max(texRgb, 0.0f), 2.2f);
                }
                const float metallic = saturate(mat.materialParams.x);
                const float3 diffuseAlbedo = baseCol * (1.0f - metallic);
                const float3 emissive = mat.emissiveOcclusion.xyz;
                const float3 sunDir = normalize(uSunDirection.xyz);
                const float ndl = saturate(dot(hitN, sunDir));
                const float hemi = saturate(hitN.y * 0.5f + 0.5f);
                const float3 directSun = uSunIrradiance.rgb * (ndl / 3.14159265f);
                const float3 groundAmbient = float3(0.08f, 0.07f, 0.06f) * getRelativeSkyBrightness(uSkyAndRayParams.xyz);
                const float3 skyAmbient = lerp(groundAmbient, uSkyAndRayParams.xyz, hemi) * 0.65f;
                float3 multiBounce = float3(0.0f, 0.0f, 0.0f);
                if (uSdfAndScParams.y > 0u)
                {
                    multiBounce = evaluateSurfaceCacheRadianceAtWorldPos(
                                      hitSurf.worldPosition,
                                      hitN,
                                      gSurfaceCacheCards,
                                      uSdfAndScParams.y,
                                      gSurfaceCacheFinalLighting,
                                      gLinearClampSampler
                                  ) *
                                  0.35f;
                }
                radiance = min(diffuseAlbedo * (directSun + skyAmbient + multiBounce) + emissive, float3(8.0f, 8.0f, 8.0f));
                hitT = q.CommittedRayT();
                hit = true;
            }
        }
    }
#else
    // P5.3/P5.6 software ray-tracing fallback: Global SDF sphere trace -> Surface Cache radiance evaluation.
    if (!hit && uSdfAndScParams.x > 0u)
    {
        const GlobalSdfTraceResult sdfTrace = sphereTraceGlobalSdf(
            uSdfLevels,
            uSdfAndScParams.x,
            gGlobalSdfVolume,
            gLinearWrapSampler,
            rayStart,
            rayDir,
            0.08f,
            maxDist,
            max(uSdfAndScParams.z, 24u)
        );
        if (sdfTrace.hit)
        {
            float3 scRad = float3(0.0f, 0.0f, 0.0f);
            if (uSdfAndScParams.y > 0u)
            {
                scRad = evaluateSurfaceCacheRadianceAtWorldPos(
                    sdfTrace.hitPos,
                    sdfTrace.hitNormal,
                    gSurfaceCacheCards,
                    uSdfAndScParams.y,
                    gSurfaceCacheFinalLighting,
                    gLinearClampSampler
                );
            }
            const float hemi = saturate(sdfTrace.hitNormal.y * 0.5f + 0.5f);
            const float3 groundAmbient = float3(0.06f, 0.05f, 0.04f) * getRelativeSkyBrightness(uSkyAndRayParams.xyz);
            const float3 fallbackAmb = lerp(groundAmbient, uSkyAndRayParams.xyz, hemi) * 0.45f;
            radiance = min(max(scRad, fallbackAmb), float3(8.0f, 8.0f, 8.0f));
            hitT = sdfTrace.hitT;
            hit = true;
        }
    }
#endif

    // P6.2 World Radiance Cache far-field fallback on miss (replaces flat sky with toroidal world radiance).
    if (!hit && uSceneCountsAndRc.z != 0u)
    {
        radiance = sampleRadianceCache(gRadianceCacheAtlas, uRadianceCache, origin, rayDir);
    }

    // Importance-sampling PDF weight normalization (keeps estimator unbiased across uniform octahedral cells).
    const float normalizedPdf = (gs_cellPdf[localIdx] / gs_totalPdf) * 64.0f;
    const float weightClamped = clamp(1.0f / max(normalizedPdf, 0.25f), 0.5f, 2.0f);
    float3 weightedRadiance = radiance * lerp(1.0f, weightClamped, 0.25f);

    // Temporally stabilize per-probe octahedral radiance to suppress 16x16 block flicker on thin window mullions.
    if (uTraceAndFrame.z != 0u)
    {
        const float3 prevRad = gPrevProbeAtlas.Load(int3(atlasCoord, 0)).rgb;
        const float3 clampLo = weightedRadiance * 0.25f;
        const float3 clampHi = max(weightedRadiance * 2.5f + 0.05f, weightedRadiance + 0.05f);
        weightedRadiance = lerp(clamp(prevRad, clampLo, clampHi), weightedRadiance, 0.25f);
    }

    gProbeRadianceAtlas[atlasCoord] = float4(weightedRadiance, hit ? hitT : maxDist);
}
