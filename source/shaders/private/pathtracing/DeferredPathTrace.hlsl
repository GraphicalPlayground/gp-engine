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
//
// Reference mode is the unbiased estimator everything else is judged by: it traces its own jittered primary rays against
// the full-detail meshes (no G-buffer, no raster LOD), tests alpha masks, reads the sharpest mip, never clamps, picks
// lights without resampling and ends paths by Russian roulette only.

#include "/Engine/RenderCore/atmosphere/AtmosphereCommon.hlsli"
#include "/Engine/RenderCore/lighting/ProceduralSky.hlsli"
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

// Lighting term kept in the output, in bits 8..11 of the flags (`PathTracingTerm`).
static const uint kLivePtTermShift            = 8u;
static const uint kLivePtTermAll              = 0u;
static const uint kLivePtTermDirect           = 1u;
static const uint kLivePtTermIndirectDiffuse  = 2u;
static const uint kLivePtTermIndirectSpecular = 3u;
static const uint kLivePtTermDirectUnshadowed = 4u;

/// Path length limit of reference mode; Russian roulette ends almost every path long before it.
static const uint kLivePtReferenceMaxBounces = 64u;

float4x4 uInvViewProj;
float4 uCameraPosition;       // xyz: camera position, w: pre-exposure of the scene color
float4 uSunDirection;         // Procedural sky. xyz: unit sun direction, w: sun illuminance
uint4 uViewportAndFrame;      // xy: width/height, z: frameIndex, w: accumFrameCount
uint4 uPathParams;            // x: maxBounces, y: spp, z: tlasIndex, w: flags
uint4 uLightParams;           // x: local light count, y: directional light count, z: instanceCount, w: materialCount
float4 uRayParams;            // x: raster LOD error in pixels, y: pixel cone spread (width / distance), z: time (s), w: ambient intensity
GeometryPoolBda uGeometryPool;
AtmosphereViewParams uAtmosphere;

/// Origin offset of rays leaving an exact ray traced hit.
static const float kLivePtHitOffset = 2e-3f;

/// Length of a ray that may leave the scene.
static const float kLivePtMaxRayDistance = 1e5f;

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;       // sqrt(albedo)
[[vk::binding(3)]] Texture2D<float4> gGBufferB;       // worldNormal * 0.5 + 0.5
[[vk::binding(4)]] Texture2D<float4> gGBufferC;       // metallic, roughness, ao
[[vk::binding(5)]] Texture2D<float2> gVelocity;       // motion vectors (prevUv - currUv)
[[vk::binding(7)]] SamplerState gLinearClampSampler;
[[vk::binding(8)]] Texture2D<float4> gPrevHistory;    // rgb: accumulated HDR, a: historyLength
[[vk::binding(9)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(10)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(11)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(12)]] StructuredBuffer<GpuLight> gAnalyticLights;   // Point, spot and area lights, indexed by `gAliasTable`.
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

[[vk::binding(21)]] StructuredBuffer<GpuLight> gRasterLights;   // The raster's list: directional lights come first.
[[vk::binding(22)]] Texture2D<float4> gAtmosphereTransmittance;
[[vk::binding(23)]] Texture2D<float4> gAtmosphereSkyView;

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

/// One committed ray hit.
struct LivePtHit
{
    bool   isHit;
    uint   instanceIndex;    // Draw slot: the BLAS holds one geometry per section, and each section owns the next slot.
    uint   primitiveIndex;
    float2 barycentrics;
    float  distance;
};

/// Surface state at one path vertex.
struct LivePtVertex
{
    float3 position;
    float3 N;           // Shading normal, facing `V`.
    float3 offsetN;     // Side rays leave from, facing `V`.
    float3 V;
    float3 tangent;
    float3 emissive;
    float  rayOffset;
    MaterialSlab slab;
};

/// Reconstructs the surface of a hit on a known instance.
RayHitSurface livePtReconstructSurface(uint instanceIndex, uint primitiveIndex, float2 barycentrics)
{
    return reconstructRayHitSurfaceBda(
        uGeometryPool, gInstanceData[instanceIndex], gWorldFromLocal[instanceIndex], primitiveIndex, barycentrics, false
    );
}

/// Material table index of a surface, `0` when it is out of range.
uint livePtGetMaterialIndex(RayHitSurface surface)
{
    return (surface.materialIndex < uLightParams.w) ? surface.materialIndex : 0u;
}

/// True when the alpha mask keeps the candidate triangle hit. Materials without a mask are opaque.
bool livePtPassesAlphaTest(uint instanceIndex, uint primitiveIndex, float2 barycentrics, RayDesc ray)
{
    if (instanceIndex >= uLightParams.z)
    {
        return true;
    }
    const uint tableIndex = min(gInstanceData[instanceIndex].materialIndex, uLightParams.w - 1u);
    const GpuMaterial material = gMaterialTable[tableIndex];
    if ((material.textures2AndFlags.y & GP_MATERIAL_FLAG_ALPHA_MASKED) == 0u)
    {
        return true;
    }
    const RayHitSurface surface = livePtReconstructSurface(instanceIndex, primitiveIndex, barycentrics);
    return livePtEvaluateHitMaterial(material, surface, surface.worldPosition, ray.Direction, 0.0f).opacity >=
           material.materialParams.z;
}

LivePtHit livePtTraceClosest(uint tlasIdx, RayDesc ray, bool isReference)
{
    LivePtHit hit = (LivePtHit)0;
    if (isReference)
    {
        // Reference mode never traces cluster cuts, so the primitive index needs no cluster remap.
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
        q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIdx)], RAY_FLAG_NONE, 0xFFu, ray);
        while (q.Proceed())
        {
            if (livePtPassesAlphaTest(
                    q.CandidateInstanceID() + q.CandidateGeometryIndex(),
                    q.CandidatePrimitiveIndex(),
                    q.CandidateTriangleBarycentrics(),
                    ray
                ))
            {
                q.CommitNonOpaqueTriangleHit();
            }
        }
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
            hit.isHit = true;
            hit.instanceIndex = q.CommittedInstanceID() + q.CommittedGeometryIndex();
            hit.primitiveIndex = q.CommittedPrimitiveIndex();
            hit.barycentrics = q.CommittedTriangleBarycentrics();
            hit.distance = q.CommittedRayT();
        }
        return hit;
    }

    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIdx)], RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        hit.isHit = true;
        hit.instanceIndex = q.CommittedInstanceID() + q.CommittedGeometryIndex();
        hit.primitiveIndex = getCommittedRayHitPrimitiveIndex(q);
        hit.barycentrics = q.CommittedTriangleBarycentrics();
        hit.distance = q.CommittedRayT();
    }
    return hit;
}

bool livePtTraceVisibility(uint tlasIdx, float3 origin, float3 dir, float tMax, bool isReference)
{
    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = 1e-3f;
    ray.TMax      = max(tMax - 2e-3f, 1e-3f);

    if (isReference)
    {
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> q;
        q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIdx)], RAY_FLAG_NONE, 0xFFu, ray);
        while (q.Proceed())
        {
            if (livePtPassesAlphaTest(
                    q.CandidateInstanceID() + q.CandidateGeometryIndex(),
                    q.CandidatePrimitiveIndex(),
                    q.CandidateTriangleBarycentrics(),
                    ray
                ))
            {
                return false;
            }
        }
        return true;
    }

    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIdx)], RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();
    return (q.CommittedStatus() == COMMITTED_NOTHING);
}

/// Sky seen by a bounce ray. The sun disk is left out: every vertex samples the sun as a light already.
float3 livePtSampleSky(float3 dir)
{
    const float3 sky = (uAtmosphere.isEnabled != 0u)
                           ? sampleAtmosphereSky(gAtmosphereSkyView, gLinearClampSampler, uAtmosphere, dir)
                           : evaluateProceduralSky(dir, uSunDirection.xyz, uSunDirection.w, false);
    return sky * uRayParams.w;
}

/// Sky seen by the camera, with the sun disk.
float3 livePtSampleBackground(float3 dir)
{
    const float3 viewDir = normalize(dir);
    if (uAtmosphere.isEnabled == 0u)
    {
        return evaluateProceduralSky(viewDir, uSunDirection.xyz, uSunDirection.w, true);
    }
    return min(
        sampleAtmosphereSky(gAtmosphereSkyView, gLinearClampSampler, uAtmosphere, viewDir) +
            evaluateAtmosphereDisks(gAtmosphereTransmittance, gLinearClampSampler, uAtmosphere, viewDir, 0.0f).rgb,
        kAtmosphereMaxRadiance
    );
}

/// Light reaching `vertex` straight from the lights, reflected toward `vertex.V`.
float3 livePtEvaluateDirect(
    LivePtVertex vertex,
    MaterialLayersContext layers,
    uint tlasIdx,
    bool useRestir,
    bool isReference,
    bool traceShadows,
    inout PtRngState rng
)
{
    float3 direct = float3(0.0f, 0.0f, 0.0f);
    const float3 origin = vertex.position + vertex.offsetN * vertex.rayOffset;

    // 1. Every directional light, over the disk of the sun.
    for (uint directionalIndex = 0u; directionalIndex < uLightParams.y; ++directionalIndex)
    {
        const LightRadiance light = evaluateLightRadiance(gRasterLights[directionalIndex], vertex.position);
        float3 T;
        float3 B;
        ptBuildOnb(light.L, T, B);
        const float2 u = ptNextRand2D(rng);
        const float radius = sqrt(u.x) * kSunAngularRadius;
        const float angle = kPtTwoPi * u.y;
        const float3 L = normalize(light.L + T * (radius * cos(angle)) + B * (radius * sin(angle)));
        const float3 contribution =
            light.irradiance * evaluateMaterialLayers(layers, vertex.V, L, gEnergyLut, gLinearClampSampler);
        if (any(contribution > 0.0f) &&
            (!traceShadows || livePtTraceVisibility(tlasIdx, origin, L, kDirectionalLightDistance, isReference)))
        {
            direct += contribution;
        }
    }

    // 2. One local light from the alias table, resampled among 8 candidates (RIS) when enabled.
    const uint localLightCount = uLightParams.x;
    if (localLightCount == 0u)
    {
        return direct;
    }
    const uint candidates = useRestir ? min(8u, localLightCount) : 1u;
    float weightSum = 0.0f;
    float chosenPHat = 0.0f;
    float3 chosenContribution = float3(0.0f, 0.0f, 0.0f);
    float3 chosenL = float3(0.0f, 1.0f, 0.0f);
    float chosenDistance = 0.0f;
    for (uint c = 0u; c < candidates; ++c)
    {
        const LightSample picked = sampleLightAliasTable(gAliasTable, localLightCount, ptNextRand(rng));
        const float2 u = ptNextRand2D(rng);
        const float resampleU = ptNextRand(rng);
        if (picked.pdf <= 1e-12f)
        {
            continue;
        }
        float lightDistance;
        const LightRadiance light =
            sampleLightRadiance(gAnalyticLights[picked.emitterIndex], vertex.position, u, lightDistance);
        const float3 contribution =
            light.irradiance * evaluateMaterialLayers(layers, vertex.V, light.L, gEnergyLut, gLinearClampSampler);
        const float pHat = dot(contribution, float3(0.2126f, 0.7152f, 0.0722f));
        const float w = pHat / picked.pdf;
        weightSum += w;
        if (w > 0.0f && resampleU * weightSum < w)
        {
            chosenPHat         = pHat;
            chosenContribution = contribution;
            chosenL            = light.L;
            chosenDistance     = lightDistance;
        }
    }
    if (chosenPHat > 1e-12f &&
        (!traceShadows || livePtTraceVisibility(tlasIdx, origin, chosenL, chosenDistance, isReference)))
    {
        direct += chosenContribution * (weightSum / (float(candidates) * chosenPHat));
    }
    return direct;
}

/// The stack without its specular lobes: what the raster composite lights with diffuse irradiance.
MaterialLayersContext livePtRemoveSpecular(MaterialLayersContext layers)
{
    layers.primaryCompensation = float3(0.0f, 0.0f, 0.0f);
    layers.secondCompensation = float3(0.0f, 0.0f, 0.0f);
    layers.coatCompensation = 0.0f;
    return layers;
}

/// Builds the path vertex of a hit. `coneWidth` is `0` in reference mode: the sharpest mip.
LivePtVertex livePtMakeHitVertex(LivePtHit hit, RayDesc ray, float coneWidth)
{
    const RayHitSurface hitSurface = livePtReconstructSurface(hit.instanceIndex, hit.primitiveIndex, hit.barycentrics);
    const GpuMaterial material = gMaterialTable[livePtGetMaterialIndex(hitSurface)];

    LivePtVertex vertex;
    // Exact world-space hit point from the hardware distance (immune to LOD drift).
    vertex.position = ray.Origin + ray.Direction * hit.distance;
    vertex.V = -ray.Direction;
    vertex.rayOffset = kLivePtHitOffset;
    vertex.offsetN = (dot(hitSurface.geometricNormal, vertex.V) < 0.0f) ? -hitSurface.geometricNormal
                                                                      : hitSurface.geometricNormal;
    const SurfaceMaterial surface =
        livePtEvaluateHitMaterial(material, hitSurface, vertex.position, ray.Direction, coneWidth);
    vertex.N = getSurfaceShadingNormal(
        hitSurface.worldNormal, hitSurface.worldTangent, hitSurface.geometricNormal, surface.tangentNormal, vertex.V
    );
    vertex.slab = makeMaterialSlabFromTable(
        material, surface.baseColor, surface.metallic, clamp(surface.roughness, 0.04f, 1.0f)
    );
    const float3 hitTangent = hitSurface.worldTangent.xyz;
    vertex.tangent =
        getMaterialAnisotropyTangent(material, hitTangent, cross(vertex.N, hitTangent) * hitSurface.worldTangent.w);
    vertex.emissive = surface.emissive;
    return vertex;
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

    const uint spp = clamp(uPathParams.y, 1u, 8u);
    const uint tlasIdx = uPathParams.z;
    const uint flags = uPathParams.w;
    const uint term = (flags >> kLivePtTermShift) & 0xFu;
    const bool refMode = (flags & kLivePtFlagReferenceMode) != 0u;
    const bool useRestir = (flags & kLivePtFlagEnableRestir) != 0u && !refMode;
    const bool useDenoiser = (flags & kLivePtFlagEnableDenoiser) != 0u;
    const bool hasHistory = (flags & kLivePtFlagHasHistory) != 0u;
    const uint maxBounces = refMode ? kLivePtReferenceMaxBounces : clamp(uPathParams.x, 1u, 6u);
    const uint pixelIdx = tid.y * width + tid.x;
    const bool keepsDirect = term == kLivePtTermAll || term == kLivePtTermDirect || term == kLivePtTermDirectUnshadowed;
    const bool keepsIndirect =
        term == kLivePtTermAll || term == kLivePtTermIndirectDiffuse || term == kLivePtTermIndirectSpecular;

    // Sky pixel: no jitter to resolve outside reference mode.
    if (depth <= 1e-6f && !refMode)
    {
        const float3 farPoint = reconstructWorldPosition(tid.xy, targetSize, 0.0f, uInvViewProj);
        const float3 sky =
            keepsDirect ? livePtSampleBackground(farPoint - uCameraPosition.xyz) : float3(0.0f, 0.0f, 0.0f);
        gOutSceneColorHDR[tid.xy] = float4(applyPreExposure(sky, uCameraPosition.w), 1.0f);
        gOutHistory[tid.xy]       = float4(sky, 1.0f);
        return;
    }

    LivePtVertex primary = (LivePtVertex)0;
    float primaryConeWidth = 0.0f;
    if (!refMode)
    {
        // Reconstruct primary hit from Phase 9 Visibility Buffer / GBuffer AOVs (zero primary rays!).
        primary.position = reconstructWorldPosition(tid.xy, targetSize, depth, uInvViewProj);
        const float3 sqrtAlbedo = gGBufferA.Load(loc).rgb;
        const float4 mr = gGBufferC.Load(loc);
        primary.slab = makeMaterialSlabFromAov(
            gMaterialTable,
            gAovMaterial.Load(loc),
            sqrtAlbedo * sqrtAlbedo,
            saturate(mr.x),
            clamp(mr.y, 0.04f, 1.0f),
            primary.tangent
        );
        primary.V = normalize(uCameraPosition.xyz - primary.position);
        primary.N = normalize(gGBufferB.Load(loc).xyz * 2.0f - 1.0f);
        primary.N = (dot(primary.N, primary.V) < 0.0f) ? -primary.N : primary.N;
        primary.offsetN = primary.N;
        primary.emissive = gPrimaryEmissive.Load(loc).rgb;

        // The raster draws a LOD up to `uRayParams.x` pixels off the LOD0 ray tracing mesh: rays leaving the primary
        // surface clear that error, else they start under the traced surface and hit it (self-shadowing, no bounce
        // light).
        const float3 neighborPos = reconstructWorldPosition(tid.xy + uint2(1u, 0u), targetSize, depth, uInvViewProj);
        primary.rayOffset = max(kLivePtHitOffset, length(neighborPos - primary.position) * uRayParams.x);
        primaryConeWidth = uRayParams.y * length(primary.position - uCameraPosition.xyz);
    }

    float3 accumRadiance = float3(0.0f, 0.0f, 0.0f);
    // First bounce outcome of sample 0 for the debug view; yellow until a bounce ray is traced.
    float3 debugBounce = float3(1.0f, 1.0f, 0.0f);
    float3 accumIndirect = float3(0.0f, 0.0f, 0.0f);

    for (uint s = 0u; s < spp; ++s)
    {
        PtRngState rng = ptInitRng(pixelIdx, uViewportAndFrame.z, s, spp);
        LivePtVertex vertex = primary;
        float coneWidth = primaryConeWidth;

        if (refMode)
        {
            // A box filter over the pixel: the average of rays through uniform points of it.
            const float2 framebufferPos = float2(tid.xy) + ptNextRand2D(rng);
            const float3 farPoint = reconstructWorldPositionAt(framebufferPos, targetSize, 0.0f, uInvViewProj);
            RayDesc cameraRay;
            cameraRay.Origin    = uCameraPosition.xyz;
            cameraRay.Direction = normalize(farPoint - uCameraPosition.xyz);
            cameraRay.TMin      = 0.0f;
            cameraRay.TMax      = kLivePtMaxRayDistance;
            const LivePtHit cameraHit = livePtTraceClosest(tlasIdx, cameraRay, true);
            if (!cameraHit.isHit || cameraHit.instanceIndex >= uLightParams.z)
            {
                accumRadiance += keepsDirect ? livePtSampleBackground(cameraRay.Direction) : float3(0.0f, 0.0f, 0.0f);
                continue;
            }
            vertex = livePtMakeHitVertex(cameraHit, cameraRay, 0.0f);
        }

        float3 radiance = keepsDirect ? vertex.emissive : float3(0.0f, 0.0f, 0.0f);
        float3 indirect = float3(0.0f, 0.0f, 0.0f);
        float3 throughput = float3(1.0f, 1.0f, 1.0f);

        for (uint bounce = 0u; bounce < maxBounces; ++bounce)
        {
            const MaterialLayersContext layers = prepareMaterialLayers(
                vertex.slab, vertex.N, vertex.V, vertex.tangent, gEnergyLut, gLinearClampSampler
            );
            if (bounce > 0u || keepsDirect)
            {
                const bool traceShadows = term != kLivePtTermDirectUnshadowed;
                const float3 directLight =
                    throughput *
                    livePtEvaluateDirect(vertex, layers, tlasIdx, useRestir, refMode, traceShadows, rng);
                radiance += directLight;
                indirect += (bounce > 0u) ? directLight : float3(0.0f, 0.0f, 0.0f);
            }

            if (bounce + 1u >= maxBounces || !keepsIndirect)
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
            const float3 wi = sampleMaterialLayers(layers, vertex.V, float3(lobeU, ptNextRand2D(rng)), bsdfPdf);
            if (bsdfPdf <= 1e-7f)
            {
                break;
            }
            float3 bsdf = evaluateMaterialLayers(layers, vertex.V, wi, gEnergyLut, gLinearClampSampler);
            if (bounce == 0u && term != kLivePtTermAll)
            {
                const float3 diffuse = evaluateMaterialLayers(
                    livePtRemoveSpecular(layers), vertex.V, wi, gEnergyLut, gLinearClampSampler
                );
                bsdf = (term == kLivePtTermIndirectDiffuse) ? diffuse : bsdf - diffuse;
            }
            throughput *= bsdf / bsdfPdf;
            // Clamp extreme firefly spikes in real-time mode (never clamp in ReferenceMode!).
            if (!refMode)
            {
                throughput = min(throughput, float3(4.0f, 4.0f, 4.0f));
            }

            RayDesc ray;
            ray.Origin    = vertex.position + vertex.offsetN * vertex.rayOffset;
            ray.Direction = wi;
            ray.TMin      = 1e-3f;
            ray.TMax      = kLivePtMaxRayDistance;
            const LivePtHit hit = livePtTraceClosest(tlasIdx, ray, refMode);

            const bool isFirstBounce = (s == 0u) && (bounce == 0u);
            if (!hit.isHit)
            {
                if (isFirstBounce)
                {
                    debugBounce = float3(0.0f, 1.0f, 0.0f);
                }
                const float3 skyLight = throughput * livePtSampleSky(wi);
                radiance += skyLight;
                indirect += skyLight;
                break;
            }
            if (isFirstBounce)
            {
                debugBounce = (hit.instanceIndex >= uLightParams.z) ? float3(0.0f, 0.0f, 1.0f)
                            : (hit.distance < 0.05f)                ? float3(1.0f, 0.0f, 1.0f)
                                                                    : float3(1.0f, 0.0f, 0.0f);
            }
            if (hit.instanceIndex >= uLightParams.z)
            {
                break;
            }

            coneWidth += refMode ? 0.0f : uRayParams.y * hit.distance;
            vertex = livePtMakeHitVertex(hit, ray, coneWidth);
            const float3 emitted = throughput * vertex.emissive;
            radiance += emitted;
            indirect += emitted;
        }

        accumRadiance += radiance;
        accumIndirect += indirect;
    }

    if ((flags & kLivePtFlagDebugIndirect) != 0u)
    {
        const float3 rawIndirect = accumIndirect / float(spp);
        gOutSceneColorHDR[tid.xy] = float4(applyPreExposure(rawIndirect, uCameraPosition.w), 1.0f);
        gOutHistory[tid.xy]       = float4(rawIndirect, 1.0f);
        return;
    }
    if ((flags & kLivePtFlagDebugBounce) != 0u)
    {
        gOutSceneColorHDR[tid.xy] = float4(applyPreExposure(debugBounce, uCameraPosition.w), 1.0f);
        gOutHistory[tid.xy]       = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float3 sampleHdr = accumRadiance / float(spp);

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
    gOutSceneColorHDR[tid.xy] = float4(applyPreExposure(finalHdr, uCameraPosition.w), 1.0f);
}
