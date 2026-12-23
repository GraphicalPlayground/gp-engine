// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Screen Probe Tracing.
// Each 8x8 threadgroup traces 64 octahedral directions for one uniform screen probe.
// Every cell of the visible hemisphere gets one jittered ray, so all cells weigh the same. Marches screen-space depth
// to gather near-field bounce radiance, then traces the scene, and falls back to sky radiance.

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/HistoryReprojection.hlsli"
#include "/Engine/Shaders/private/gi/probes/ScreenProbeCommon.hlsli"
#include "/Engine/Shaders/private/gi/radiancecache/RadianceCacheCommon.hlsli"
#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"
#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"
#if defined(GP_GI_ENABLE_HWRT)
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/Shaders/private/gi/tracing/GiRayLocalLights.hlsli"
#include "/Engine/Shaders/private/gi/tracing/GiRaySunVisibility.hlsli"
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
float4 uSunDirection;       // xyz = unit sun direction, w = 1 / pre-exposure of the previous scene color
float4 uSunIrradiance;      // rgb = sun illuminance at the camera, w = brightest radiance a ray may return
uint4 uSceneCountsAndRc;    // x = instanceCount, y = materialCount, z = hasRadianceCache, w = reserved
GeometryPoolBda uGeometryPool;
RadianceCacheParamsGpu uRadianceCache;
uint4 uSdfAndScParams;      // x = sdfLevelCount, y = surfaceCacheCardCount, z = sdfMaxSteps, w = reserved
Clipmap3DLevelParams uSdfLevels[GP_CLIPMAP_3D_MAX_LEVELS];
float4x4 uInvPrevViewProj;
uint4 uRayLightParams;      // x = first local light, y = local light count, z = emissive draw count,
                            // w = texels per sky capture quadrant (0: none)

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
[[vk::binding(13)]] Texture2D<float4> gSurfaceCacheLighting;
[[vk::binding(14)]] SamplerState gLinearWrapSampler;
[[vk::binding(15)]] Texture2D<float> gPrevSceneDepth;
#if defined(GP_GI_ENABLE_HWRT)
[[vk::binding(16)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(17)]] StructuredBuffer<GiEmissiveDraw> gEmissiveDraws;
[[vk::binding(18)]] Texture2D<float4> gSkyIBL;
[[vk::binding(19)]] Texture2DArray<float2> gEnergyLut;   // Layered BSDF energy tables.
#endif

// A probe stands for a whole tile, and its neighbors for leaves in front and behind, so it accepts more than a pixel.
static const float kProbeHistoryPlaneTolerance = 0.05f;

#if defined(GP_GI_ENABLE_HWRT)
#define kGiTlasIndex uTraceAndFrame.w
#define kGiSceneCounts uSceneCountsAndRc
#include "/Engine/Shaders/private/gi/tracing/GiRayBounce.hlsli"
#endif

// Directions a cell chooses its ray from: 8 bring the light of every height within about 5 % of the exact cosine.
static const uint kCellCandidates = 8u;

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
        gProbeRadianceAtlas[atlasCoord] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }

    const float3 origin = probe.worldPosAndDepth.xyz;
    const float3 surfaceNormal = normalize(probe.normalAndPackedCoord.xyz);

    // Stratified jitter inside this octahedral cell; skip below-horizon directions.
    const float jx = screenProbeHash(uint3(atlasCoord, uTraceAndFrame.x * 2u));
    const float jy = screenProbeHash(uint3(atlasCoord, uTraceAndFrame.x * 2u + 1u));
    // A cell reaches over many degrees and the filter weighs it as a whole, so its rays follow the cosine themselves: evenly
    // spread rays would count light just above the horizon up to five times. One of a few candidates is kept by its weight.
    float3 rayDir = surfaceNormal;
    float candidateWeightSum = 0.0f;
    float pick = screenProbeHash(uint3(atlasCoord.yx, uTraceAndFrame.x * 2u + 1u));
    for (uint candidate = 0u; candidate < kCellCandidates; ++candidate)
    {
        const float2 jitter = frac(float2(jx, jy) + float(candidate) * float2(0.7548777f, 0.5698403f));
        const float3 direction =
            screenProbeOctDecode((float2(localId.xy) + jitter) / float(GP_SCREEN_PROBE_OCT_RES));
        const float candidateWeight = getScreenProbeCosineWeight(direction, surfaceNormal);
        candidateWeightSum += candidateWeight;
        const float share = (candidateWeight > 0.0f) ? (candidateWeight / candidateWeightSum) : 0.0f;
        if (pick < share)
        {
            rayDir = direction;
            pick /= share;
        }
        else
        {
            pick = (pick - share) / max(1.0f - share, 1e-6f);
        }
    }

    if (candidateWeightSum <= 0.0f)
    {
        // Not traced, which is not black: the negative distance tells every reader to skip the cell.
        gProbeRadianceAtlas[atlasCoord] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }

    // Screen-space depth march along rayDir from probe origin.
    uint maxSteps = max(uTraceAndFrame.y, 8u);
#if defined(GP_GI_ENABLE_HWRT)
    if (uTraceAndFrame.w != 0xFFFFFFFFu && uSceneCountsAndRc.x > 0u)
    {
        maxSteps = 0u;   // Rays find the exact hit below; the march also hits things that are only near on screen.
    }
#endif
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
        // Relative: depth is about near / distance, so a fixed band would accept anything behind far surfaces.
        const float thickness = sceneDepth * 0.08f;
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
                    const float prevDepth = prevClip.z / prevClip.w;
                    if (abs(gPrevSceneDepth.Load(int3(prevPx, 0)) - prevDepth) < prevDepth * 0.08f)
                    {
                        radiance = min(gSceneColorPrev.Load(int3(prevPx, 0)).rgb * uSunDirection.w, uSunIrradiance.w);
                        hitT = t;
                        hit = true;
                    }
                }
            }
            break;
        }
    }

#if defined(GP_GI_ENABLE_HWRT)
    // Off-screen world-space fallback via inline hardware RayQuery against the live TLAS + RayHitFetch.
    if (!hit && uTraceAndFrame.w != 0xFFFFFFFFu && uSceneCountsAndRc.x > 0u)
    {
        uint rng = (atlasCoord.x * 73856093u) ^ (atlasCoord.y * 19349663u) ^ (uTraceAndFrame.x * 83492791u);
        const float3 ground = float3(0.08f, 0.07f, 0.06f) * getRelativeSkyBrightness(uSkyAndRayParams.xyz);
        if (!traceGiPath(rayStart, rayDir, 2.0f, uSkyAndRayParams.xyz, ground, rng, radiance, hitT))
        {
            radiance = sampleGiSky(rayDir, uSkyAndRayParams.xyz, ground);
        }
        hit = true;   // The ray settled it, sky included: the radiance cache only stands in without rays.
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
                    gSurfaceCacheLighting,
                    gLinearClampSampler
                );
            }
            const float hemi = saturate(sdfTrace.hitNormal.y * 0.5f + 0.5f);
            const float3 groundAmbient = float3(0.06f, 0.05f, 0.04f) * getRelativeSkyBrightness(uSkyAndRayParams.xyz);
            const float3 fallbackAmb = lerp(groundAmbient, uSkyAndRayParams.xyz, hemi) * 0.45f;
            radiance = min(max(scRad, fallbackAmb), uSunIrradiance.w);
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

    // Temporally stabilize per-probe octahedral radiance to suppress 16x16 block flicker on thin window mullions.
    if (uTraceAndFrame.z != 0u)
    {
        // The history follows the surface: the same tile showed another one before the camera moved.
        const float4 prevClip = mul(uPrevViewProj, float4(origin, 1.0f));
        const float2 prevNdc = prevClip.xy / max(prevClip.w, 1e-5f);
        float4 prev = float4(0.0f, 0.0f, 0.0f, -1.0f);
        if (prevClip.w > 1e-5f && all(abs(prevNdc) < 1.0f))
        {
            const float2 prevPixel = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f) * screenSize;
            const uint2 prevProbe = min(uint2(prevPixel) / GP_SCREEN_PROBE_SPACING, uScreenAndGridDims.zw - 1u);
            const uint2 prevProbePixel = getScreenProbePixel(prevProbe, uTraceAndFrame.x - 1u, uScreenAndGridDims.xy);
            if (isPreviousSurface(
                    int2(prevProbePixel), screenSize, origin, surfaceNormal, kProbeHistoryPlaneTolerance,
                    gPrevSceneDepth, uInvPrevViewProj
                ))
            {
                prev = gPrevProbeAtlas.Load(int3(prevProbe * GP_SCREEN_PROBE_OCT_RES + localId.xy, 0));
            }
        }
        if (prev.w >= 0.0f)
        {
            // Not clamped to the new ray: one ray often finds no light, and would cut the history of a lit cell to black.
            // Old light is gone after about eight frames anyway.
            radiance = lerp(prev.rgb / kGiStorageScale, radiance, 0.25f);
        }
    }

    gProbeRadianceAtlas[atlasCoord] = float4(min(radiance * kGiStorageScale, kMaxHalfFloat), hit ? hitT : maxDist);
}
