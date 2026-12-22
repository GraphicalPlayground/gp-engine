// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Live Hybrid Path Tracer + ReSTIR + Spatiotemporal Denoiser / Reference Mode pass for `DeferredRenderer`.
// Consumes Phase 9 Visibility Buffer / GBuffer AOVs (`SceneDepth`, `GBufferA/B/C`, `Velocity`) for zero-cost
// primary hits, traces multi-bounce `VK_KHR_ray_query` secondary & shadow rays against `RayTracingSceneManager`'s
// bindless TLAS (`Set 5, Binding 6`) + `RayHitFetch.hlsli` + `LightTree` Alias Table + directional sun + `SkyIBL`,
// and applies temporal accumulation (SVGF/ReBLUR or unbiased `r.PathTracing.ReferenceMode` 1/N) into `SceneColorHDR`.
// Every vertex shades with the layered BSDF the raster passes use (`MaterialLayers.hlsli`): the primary stack comes from
// the G-buffer + `AovMaterial`, secondary ones from the hit's material entry, and `sampleMaterialLayers` picks bounces.
// Hits evaluate their material (`MaterialEvaluation.hlsli`) with a texture footprint from a ray cone: the pixel's cone,
// carried along the path. Bounces do not widen it, so textures are never blurred beyond what the pixel resolves.

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/LightTree.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"
#include "/Engine/Shaders/private/pathtracing/PathTracerCommon.hlsli"
#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"

static const uint kLivePtFlagEnableRestir   = (1u << 0u);
static const uint kLivePtFlagEnableDenoiser = (1u << 1u);
static const uint kLivePtFlagReferenceMode  = (1u << 2u);
static const uint kLivePtFlagHasHistory     = (1u << 3u);
static const uint kLivePtFlagDebugBounce    = (1u << 4u);
static const uint kLivePtFlagDebugIndirect  = (1u << 5u);

float4x4 uInvViewProj;
float4 uCameraPosition;       // xyz: camera position, w: sun intensity
float4 uSunDirection;         // xyz: unit sun direction, w: sky IBL mip count
uint4 uViewportAndFrame;      // xy: width/height, z: frameIndex, w: accumFrameCount
uint4 uPathParams;            // x: maxBounces, y: spp, z: tlasIndex, w: flags
uint4 uLightParams;           // x: emitterCount, y: analyticLightCount, z: instanceCount, w: materialCount
float4 uRayParams;            // x: raster LOD error in pixels, y: pixel cone spread (width / distance), z: time (s), w: unused
GeometryPoolBda uGeometryPool;

/// Origin offset of rays leaving an exact ray traced hit.
static const float kLivePtHitOffset = 2e-3f;

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;       // sqrt(albedo)
[[vk::binding(3)]] Texture2D<float4> gGBufferB;       // worldNormal * 0.5 + 0.5
[[vk::binding(4)]] Texture2D<float4> gGBufferC;       // metallic, roughness, ao
[[vk::binding(5)]] Texture2D<float2> gVelocity;       // motion vectors (prevUv - currUv)
[[vk::binding(6)]] Texture2D<float4> gSkyIBL;
[[vk::binding(7)]] SamplerState gLinearClampSampler;
[[vk::binding(8)]] Texture2D<float4> gPrevHistory;    // rgb: accumulated HDR, a: historyLength
[[vk::binding(9)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(10)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(11)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(12)]] StructuredBuffer<GpuLight> gAnalyticLights;
[[vk::binding(13)]] StructuredBuffer<LightAliasEntry> gAliasTable;
[[vk::binding(14)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutSceneColorHDR;
[[vk::binding(15)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> gOutHistory;
[[vk::binding(16)]] Texture2D<float4> gPrimaryEmissive;   // Linear HDR emissive of the primary surface.
[[vk::binding(17)]] Texture2DArray<float2> gEnergyLut;    // Layered BSDF energy tables (`EnergyConservation.hlsli`).
[[vk::binding(18)]] Texture2D<uint2> gAovMaterial;        // Primary material index + shading tangent (`MaterialClosures.hlsli`).

[[vk::binding(19)]] SamplerState gMaterialSampler;
#if GP_COMPILED_MATERIAL
[[vk::binding(20)]] ByteAddressBuffer gMaterialParameters;
#endif

[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];
[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);

#include "/Engine/Shaders/private/materials/MaterialEvaluation.hlsli"

/// Evaluates the material of a ray hit whose cone is `coneWidth` world units wide.
SurfaceMaterial livePtEvaluateHitMaterial(
    GpuMaterial material, RayHitSurface hit, float3 position, float3 rayDirection, float coneWidth
)
{
    // The cone stretches over a tilted surface; the clamp stops grazing hits from reading the last mip.
    const float footprint = coneWidth / max(abs(dot(hit.worldNormal, rayDirection)), 0.1f);
    float3 T;
    float3 B;
    ptBuildOnb(hit.worldNormal, T, B);

    SurfaceMaterialInputs inputs;
    inputs.worldPosition = position;
    inputs.worldPositionDdx = T * footprint;
    inputs.worldPositionDdy = B * footprint;
    inputs.uv = hit.uv;
    inputs.uvDdx = float2(footprint * hit.uvPerWorldUnit, 0.0f);
    inputs.uvDdy = float2(0.0f, footprint * hit.uvPerWorldUnit);
    inputs.time = uRayParams.z;
    return evaluateSurfaceMaterial(material, inputs);
}

bool livePtTraceVisibility(uint tlasIdx, float3 origin, float3 dir, float tMax)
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

float3 livePtSampleSky(float3 dir)
{
    const float2 skyUV = getIBLAtlasUV(octahedralEncode(normalize(dir)), 0u, uSunDirection.w);
    return gSkyIBL.SampleLevel(gLinearClampSampler, skyUV, 0.0f).rgb;
}

float3 livePtEvaluateDirect(
    float3 pos,
    float3 N,
    float3 V,
    MaterialLayersContext layers,
    uint tlasIdx,
    bool useRestir,
    float rayOffset,
    inout PtRngState rng
)
{
    float3 direct = float3(0.0f, 0.0f, 0.0f);

    // 1. Directional sun with subtle soft-disk jitter + VK_KHR_ray_query shadow ray.
    const float sunIntensity = uCameraPosition.w;
    if (sunIntensity > 1e-4f)
    {
        float3 sT;
        float3 sB;
        const float3 sunDir = normalize(uSunDirection.xyz);
        ptBuildOnb(sunDir, sT, sB);
        const float2 diskU = ptNextRand2D(rng);
        const float r = sqrt(diskU.x) * 0.012f;
        const float a = kPtTwoPi * diskU.y;
        const float3 L = normalize(sunDir + sT * (r * cos(a)) + sB * (r * sin(a)));
        const float NoL = dot(N, L);
        if (NoL > 0.0f && livePtTraceVisibility(tlasIdx, pos + N * rayOffset, L, 1e4f))
        {
            direct += evaluateMaterialLayers(layers, V, L, gEnergyLut, gLinearClampSampler) *
                      float3(1.0f, 0.96f, 0.90f) * sunIntensity;
        }
    }

    // 2. Analytic scene lights via LightTree Alias Table (with M=8 ReSTIR RIS when enabled).
    const uint emitterCount = uLightParams.x;
    const uint analyticCount = uLightParams.y;
    if (emitterCount > 0u && analyticCount > 0u)
    {
        const uint candidates = useRestir ? min(8u, emitterCount) : 1u;
        uint chosenIdx = 0xFFFFFFFFu;
        float chosenWeightSum = 0.0f;
        float chosenPHat = 0.0f;
        float3 chosenContrib = float3(0.0f, 0.0f, 0.0f);
        float3 chosenL = float3(0.0f, 1.0f, 0.0f);
        float chosenDist = 0.0f;

        for (uint c = 0u; c < candidates; ++c)
        {
            const LightSample ls = sampleLightAliasTable(gAliasTable, emitterCount, ptNextRand(rng));
            if (ls.isEmissive != 0u || ls.emitterIndex >= analyticCount || ls.pdf <= 1e-12f)
            {
                continue;
            }
            const GpuLight light = gAnalyticLights[ls.emitterIndex];
            // Directional sun is already evaluated with soft-disk shadows via `uSunDirection` above.
            if (light.type == kLightTypeDirectional && sunIntensity > 1e-4f)
            {
                continue;
            }
            float3 L = float3(0.0f, 1.0f, 0.0f);
            float dist = 1e4f;
            float3 Li = float3(0.0f, 0.0f, 0.0f);
            if (light.type == kLightTypeDirectional)
            {
                L = normalize(-light.direction);
                Li = light.color;
            }
            else
            {
                const float3 toLight = light.position - pos;
                const float rawDistSq = max(dot(toLight, toLight), 1e-4f);
                dist = sqrt(rawDistSq);
                L = toLight / dist;
                Li = light.color / max(rawDistSq, 0.16f);
                if (light.type == kLightTypeSpot)
                {
                    Li *= computeSpotConeFalloff(
                        dot(-L, normalize(light.direction)), light.spotCosOuter, light.spotCosInner
                    );
                }
            }
            const float NoL = dot(N, L);
            if (NoL <= 0.0f)
            {
                continue;
            }
            const float3 contrib = Li * evaluateMaterialLayers(layers, V, L, gEnergyLut, gLinearClampSampler);
            const float pHat = dot(contrib, float3(0.2126f, 0.7152f, 0.0722f));
            const float w = pHat / ls.pdf;
            chosenWeightSum += w;
            if (w > 0.0f && ptNextRand(rng) * chosenWeightSum < w)
            {
                chosenIdx     = ls.emitterIndex;
                chosenPHat    = pHat;
                chosenContrib = contrib;
                chosenL       = L;
                chosenDist    = dist;
            }
        }

        if (chosenIdx != 0xFFFFFFFFu && chosenPHat > 1e-12f)
        {
            const float W = chosenWeightSum / (float(candidates) * chosenPHat);
            if (livePtTraceVisibility(tlasIdx, pos + N * rayOffset, chosenL, chosenDist))
            {
                direct += chosenContrib * W;
            }
        }
    }

    return direct;
}

[numthreads(8, 8, 1)]
void mainCS(uint3 tid : SV_DispatchThreadID)
{
    const uint width = uViewportAndFrame.x;
    const uint height = uViewportAndFrame.y;
    if (tid.x >= width || tid.y >= height)
    {
        return;
    }

    const int3 loc = int3(tid.xy, 0);
    const float depth = gSceneDepth.Load(loc);
    const float2 targetSize = float2(width, height);

    // Sky pixel: sample procedural sky IBL directly.
    if (depth <= 1e-6f)
    {
        const float3 farPoint = reconstructWorldPosition(tid.xy, targetSize, 0.0f, uInvViewProj);
        const float3 sky = livePtSampleSky(farPoint - uCameraPosition.xyz);
        gOutSceneColorHDR[tid.xy] = float4(sky, 1.0f);
        gOutHistory[tid.xy]       = float4(sky, 1.0f);
        return;
    }

    // Reconstruct primary hit from Phase 9 Visibility Buffer / GBuffer AOVs (zero primary rays!).
    const float3 primaryPos = reconstructWorldPosition(tid.xy, targetSize, depth, uInvViewProj);
    const float3 sqrtAlbedo = gGBufferA.Load(loc).rgb;
    const float3 primaryAlbedo = sqrtAlbedo * sqrtAlbedo;
    const float3 primaryN = normalize(gGBufferB.Load(loc).xyz * 2.0f - 1.0f);
    const float4 mr = gGBufferC.Load(loc);
    const float primaryMetallic = saturate(mr.x);
    const float primaryRoughness = clamp(mr.y, 0.04f, 1.0f);
    float3 primaryTangent;
    const MaterialSlab primarySlab = makeMaterialSlabFromAov(
        gMaterialTable, gAovMaterial.Load(loc), primaryAlbedo, primaryMetallic, primaryRoughness, primaryTangent
    );

    // The raster draws a LOD up to `uRayParams.x` pixels off the LOD0 ray tracing mesh: rays leaving the primary
    // surface clear that error, else they start under the traced surface and hit it (self-shadowing, no bounce light).
    const float3 neighborPos = reconstructWorldPosition(tid.xy + uint2(1u, 0u), targetSize, depth, uInvViewProj);
    const float pixelWorldSize = length(neighborPos - primaryPos);
    const float primaryRayOffset = max(kLivePtHitOffset, pixelWorldSize * uRayParams.x);

    const uint maxBounces = clamp(uPathParams.x, 1u, 6u);
    const uint spp = clamp(uPathParams.y, 1u, 8u);
    const uint tlasIdx = uPathParams.z;
    const uint flags = uPathParams.w;
    const bool useRestir = (flags & kLivePtFlagEnableRestir) != 0u;
    const bool useDenoiser = (flags & kLivePtFlagEnableDenoiser) != 0u;
    const bool refMode = (flags & kLivePtFlagReferenceMode) != 0u;
    const bool hasHistory = (flags & kLivePtFlagHasHistory) != 0u;
    const uint pixelIdx = tid.y * width + tid.x;

    float3 accumRadiance = float3(0.0f, 0.0f, 0.0f);
    // First bounce outcome of sample 0 for the debug view; yellow until a bounce ray is traced.
    float3 debugBounce = float3(1.0f, 1.0f, 0.0f);
    float3 accumIndirect = float3(0.0f, 0.0f, 0.0f);

    for (uint s = 0u; s < spp; ++s)
    {
        PtRngState rng = ptInitRng(pixelIdx, uViewportAndFrame.z, s, spp);

        float3 pos = primaryPos;
        float3 N = primaryN;
        float3 V = normalize(uCameraPosition.xyz - pos);
        if (dot(N, V) < 0.0f)
        {
            N = -N;
        }
        MaterialSlab slab = primarySlab;
        float3 tangent = primaryTangent;

        float3 radiance = float3(0.0f, 0.0f, 0.0f);
        float3 throughput = float3(1.0f, 1.0f, 1.0f);
        float rayOffset = primaryRayOffset;
        float coneWidth = uRayParams.y * length(primaryPos - uCameraPosition.xyz);

        for (uint bounce = 0u; bounce < maxBounces; ++bounce)
        {
            const MaterialLayersContext layers =
                prepareMaterialLayers(slab, N, V, tangent, gEnergyLut, gLinearClampSampler);
            const float3 directLight =
                throughput * livePtEvaluateDirect(pos, N, V, layers, tlasIdx, useRestir, rayOffset, rng);
            radiance += directLight;
            if (bounce == 0u)
            {
                accumIndirect -= directLight;
            }

            if (bounce + 1u >= maxBounces)
            {
                break;
            }

            if (bounce >= 2u)
            {
                const float maxComp = max(throughput.r, max(throughput.g, throughput.b));
                const float pSurvive = clamp(maxComp, 0.05f, 0.95f);
                if (ptNextRand(rng) > pSurvive)
                {
                    break;
                }
                throughput /= pSurvive;
            }

            const float lobeU = ptNextRand(rng);
            float bsdfPdf;
            const float3 wi = sampleMaterialLayers(layers, V, float3(lobeU, ptNextRand2D(rng)), bsdfPdf);
            if (bsdfPdf <= 1e-7f)
            {
                break;
            }
            throughput *= evaluateMaterialLayers(layers, V, wi, gEnergyLut, gLinearClampSampler) / bsdfPdf;
            // Clamp extreme firefly spikes in real-time mode (never clamp in ReferenceMode!).
            if (!refMode)
            {
                throughput = min(throughput, float3(4.0f, 4.0f, 4.0f));
            }

            RayDesc secRay;
            secRay.Origin    = pos + N * rayOffset;
            secRay.Direction = wi;
            secRay.TMin      = 1e-3f;
            secRay.TMax      = 500.0f;

            RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
            q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIdx)], RAY_FLAG_NONE, 0xFFu, secRay);
            q.Proceed();

            const bool isFirstBounce = (s == 0u) && (bounce == 0u);
            if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            {
                if (isFirstBounce)
                {
                    debugBounce = float3(0.0f, 1.0f, 0.0f);
                }
                radiance += throughput * livePtSampleSky(wi);
                break;
            }

            // The BLAS holds one geometry per LOD 0 section, and each section owns the next draw slot.
            const uint instId = q.CommittedInstanceID() + q.CommittedGeometryIndex();
            if (isFirstBounce)
            {
                debugBounce = (instId >= uLightParams.z) ? float3(0.0f, 0.0f, 1.0f)
                            : (q.CommittedRayT() < 0.05f) ? float3(1.0f, 0.0f, 1.0f)
                                                          : float3(1.0f, 0.0f, 0.0f);
            }
            if (instId >= uLightParams.z)
            {
                break;
            }
            const SceneInstanceData inst = gInstanceData[instId];
            const PackedTransform3x4 xform = gWorldFromLocal[instId];
            const RayHitSurface hitSurf = reconstructRayHitSurfaceBda(
                uGeometryPool, inst, xform, getCommittedRayHitPrimitiveIndex(q), q.CommittedTriangleBarycentrics(), false
            );
            const uint matIdx = (hitSurf.materialIndex < uLightParams.w) ? hitSurf.materialIndex : 0u;
            const GpuMaterial mat = gMaterialTable[matIdx];

            // Exact world-space hit point directly from hardware `CommittedRayT()` (immune to LOD drift).
            pos = secRay.Origin + secRay.Direction * q.CommittedRayT();
            rayOffset = kLivePtHitOffset;
            V = -wi;
            coneWidth += uRayParams.y * q.CommittedRayT();
            const SurfaceMaterial surface = livePtEvaluateHitMaterial(mat, hitSurf, pos, wi, coneWidth);
            N = getSurfaceShadingNormal(hitSurf.worldNormal, hitSurf.worldTangent, surface.tangentNormal, V);
            slab = makeMaterialSlabFromTable(
                mat, surface.baseColor, surface.metallic, clamp(surface.roughness, 0.04f, 1.0f)
            );
            const float3 hitTangent = hitSurf.worldTangent.xyz;
            tangent = getMaterialAnisotropyTangent(mat, hitTangent, cross(N, hitTangent) * hitSurf.worldTangent.w);
            radiance += throughput * surface.emissive;
        }

        accumRadiance += radiance;
        accumIndirect += radiance;
    }

    if ((flags & kLivePtFlagDebugIndirect) != 0u)
    {
        const float3 rawIndirect = accumIndirect / float(spp);
        gOutSceneColorHDR[tid.xy] = float4(rawIndirect, 1.0f);
        gOutHistory[tid.xy]       = float4(rawIndirect, 1.0f);
        return;
    }
    if ((flags & kLivePtFlagDebugBounce) != 0u)
    {
        gOutSceneColorHDR[tid.xy] = float4(debugBounce, 1.0f);
        gOutHistory[tid.xy]       = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    // Emission is noise-free: add it once after averaging the traced samples.
    const float3 sampleHdr = accumRadiance / float(spp) + gPrimaryEmissive.Load(loc).rgb;

    // Temporal accumulation: unbiased 1/N in ReferenceMode, or motion-reprojected + disocclusion-clamped blend.
    float3 finalHdr = sampleHdr;
    float newHistLen = 1.0f;

    if (refMode && hasHistory)
    {
        const float4 prevH = gPrevHistory.Load(loc);
        newHistLen = prevH.a + 1.0f;
        finalHdr = lerp(prevH.rgb, sampleHdr, rcp(max(newHistLen, 1.0f)));
    }
    else if (useDenoiser && hasHistory)
    {
        const float2 currUv = (float2(tid.xy) + 0.5f) / targetSize;
        const float2 vel = gVelocity.Load(loc);
        const float2 prevUv = currUv - vel;
        if (all(prevUv >= 0.0f) && all(prevUv <= 1.0f))
        {
            const float4 prevH = gPrevHistory.SampleLevel(gLinearClampSampler, prevUv, 0.0f);
            if (prevH.a > 0.5f)
            {
                // Velocity-aware history cap + luminance disocclusion rejection prevents ghosting on fast pans.
                const float motionPx = length(vel * targetSize);
                const float maxHist = (motionPx > 0.5f) ? 6.0f : 24.0f;
                const float prevLum = dot(prevH.rgb, float3(0.2126f, 0.7152f, 0.0722f));
                const float currLum = dot(sampleHdr, float3(0.2126f, 0.7152f, 0.0722f));
                const float lumRatio = abs(prevLum - currLum) / max(max(prevLum, currLum), 0.15f);
                const bool disoccluded = (motionPx > 1.5f) && (lumRatio > 0.65f);
                if (!disoccluded)
                {
                    newHistLen = min(prevH.a + 1.0f, maxHist);
                    const float alpha = max((motionPx > 0.5f) ? 0.18f : 0.06f, rcp(newHistLen));
                    finalHdr = lerp(prevH.rgb, sampleHdr, alpha);
                }
            }
        }
    }

    gOutHistory[tid.xy]       = float4(finalHdr, newHistLen);
    gOutSceneColorHDR[tid.xy] = float4(finalHdr, 1.0f);
}
