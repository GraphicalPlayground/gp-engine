// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.3 Rough & Glossy Reflection Tracing.
// Uses VNDF GGX sampling (exact mirror reflection below roughness 0.03), marches screen-space
// Reverse-Z depth against previous-frame HDR scene color, and falls back to sky radiance on miss.

#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/gi/reflections/GiReflectionCommon.hlsli"
#include "/Engine/Shaders/private/gi/sdf/GlobalSdfCommon.hlsli"
#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"
#include "/Engine/Shaders/private/lighting/stochastic/StochasticLightingCommon.hlsli"
#if defined(GP_GI_ENABLE_HWRT)
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/Shaders/private/gi/tracing/GiRaySunVisibility.hlsli"
#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"
#else
#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"
#endif

float4x4 uViewProj;
float4x4 uInvViewProj;
float4x4 uPrevViewProj;
float4 uCameraPosAndMaxT;   // xyz = camera world pos, w = maxTraceDistance
uint4 uDimsAndFrame;        // xy = width/height, z = frameIndex, w = tlasIndex (0xFFFFFFFF if none)
float4 uSkyAndRoughness;    // xyz = sky radiance, w = maxRoughness
float4 uSunDirection;       // xyz = unit sun direction, w = 1 / pre-exposure of the previous scene color
float4 uSunIrradiance;      // rgb = sun illuminance at the camera, w = brightest radiance a ray may return
float4 uGroundRadiance;     // rgb = radiance of the far ground, w = unused
uint4 uSceneCounts;         // x = instanceCount, y = materialCount, z = stochasticTileCountX (0=off), w = stochasticTileCountY
GeometryPoolBda uGeometryPool;
uint4 uSdfAndScParams;      // x = sdfLevelCount, y = surfaceCacheCardCount, z = sdfMaxSteps, w = reserved
Clipmap3DLevelParams uSdfLevels[GP_CLIPMAP_3D_MAX_LEVELS];

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gWorldNormal;
[[vk::binding(3)]] Texture2D<float4> gMetallicRoughness;
[[vk::binding(4)]] Texture2D<float4> gSceneColorPrev;
[[vk::binding(5)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gRawReflections;
#if defined(GP_GI_ENABLE_HWRT)
[[vk::binding(6)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(7)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(8)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];
[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);
#endif
[[vk::binding(9)]] SamplerState gLinearClampSampler;
[[vk::binding(10)]] StructuredBuffer<uint> gStochasticTileBitmask;
[[vk::binding(11)]] Texture3D<float> gGlobalSdfVolume;
[[vk::binding(12)]] StructuredBuffer<SurfaceCacheCardGpu> gSurfaceCacheCards;
[[vk::binding(13)]] Texture2D<float4> gSurfaceCacheFinalLighting;
[[vk::binding(14)]] SamplerState gLinearWrapSampler;
[[vk::binding(15)]] Texture2D<float> gPrevSceneDepth;

[numthreads(8, 8, 1)]
void traceReflectionsCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uDimsAndFrame.x || pixel.y >= uDimsAndFrame.y)
    {
        return;
    }

    // P5.8: Skip entire 8x8 tile when shared stochastic classification marked no reflective surfaces.
    if (uSceneCounts.z > 0u && uSceneCounts.w > 0u)
    {
        const uint tx = min(pixel.x >> 3u, uSceneCounts.z - 1u);
        const uint ty = min(pixel.y >> 3u, uSceneCounts.w - 1u);
        if ((gStochasticTileBitmask[ty * uSceneCounts.z + tx] & GP_STOCHASTIC_TILE_NEEDS_REFLECTIONS) == 0u)
        {
            gRawReflections[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 1e-6f)
    {
        gRawReflections[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float roughness = gMetallicRoughness.Load(int3(pixel, 0)).y;
    if (roughness > uSkyAndRoughness.w)
    {
        gRawReflections[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float2 screenSize = float2(uDimsAndFrame.xy);
    const float3 worldPos = reconstructWorldPosition(pixel, screenSize, depth, uInvViewProj);
    const float3 N = normalize(gWorldNormal.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const float3 V = normalize(uCameraPosAndMaxT.xyz - worldPos);

    const float2 randU = float2(
        reflHash(uint3(pixel, uDimsAndFrame.z * 2u)),
        reflHash(uint3(pixel, uDimsAndFrame.z * 2u + 1u))
    );
    const float3 R = sampleGgxReflectionDir(N, V, roughness, randU);

    const uint maxSteps = 32u;
    const float maxDist = max(uCameraPosAndMaxT.w, 1.0f);
    const float3 rayStart = worldPos + N * 0.06f;
    // Exact mirrors/glass use deterministic march steps so thin window frames do not strobe between SSR and HWRT.
    const float stepJitter = (roughness <= 0.03f) ? 0.0f : (0.5f * randU.x);

    float3 radiance = (R.y >= 0.0f) ? uSkyAndRoughness.xyz : uGroundRadiance.rgb;
    float hitT = maxDist;
    bool hit = false;

    for (uint step = 1u; step <= maxSteps; ++step)
    {
        const float fracT = (float(step) - 0.5f + stepJitter) / float(maxSteps);
        const float t = maxDist * (fracT * fracT);
        const float3 samplePos = rayStart + R * t;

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

        const int2 tapPixel = clamp(int2(uv * screenSize), int2(0, 0), int2(uDimsAndFrame.xy) - 1);
        const float sceneDepth = gSceneDepth.Load(int3(tapPixel, 0));
        if (sceneDepth <= 1e-6f)
        {
            continue;
        }

        const float depthDelta = sceneDepth - ndc.z;
        // Relative: depth is about near / distance, so a fixed band would accept anything behind far surfaces.
        const float thickness = sceneDepth * 0.06f;
        if (depthDelta > 0.0f && depthDelta < thickness)
        {
            // Reproject hit point into previous frame's screen space; fall through to HWRT if it was not visible.
            const float4 prevClip = mul(uPrevViewProj, float4(samplePos, 1.0f));
            if (prevClip.w > 1e-5f)
            {
                const float2 prevNdc = prevClip.xy / prevClip.w;
                const float2 prevUv = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
                if (all(prevUv >= 0.0f) && all(prevUv < 1.0f))
                {
                    const int2 prevPx = clamp(int2(prevUv * screenSize), int2(0, 0), int2(uDimsAndFrame.xy) - 1);
                    const float prevDepth = prevClip.z / prevClip.w;
                    if (abs(gPrevSceneDepth.Load(int3(prevPx, 0)) - prevDepth) < prevDepth * 0.06f)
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
    // Off-screen world-space reflection fallback via hardware inline RayQuery + RayHitFetch.
    if (!hit && uDimsAndFrame.w != 0xFFFFFFFFu && uSceneCounts.x > 0u)
    {
        RayDesc rtRay;
        rtRay.Origin = rayStart;
        rtRay.Direction = R;
        rtRay.TMin = 0.04f;
        // `maxDist` limits the screen march only: a wall past it must not turn into open sky.
        rtRay.TMax = GP_GI_RAY_LENGTH;

        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(gTLAS[NonUniformResourceIndex(uDimsAndFrame.w)], RAY_FLAG_NONE, 0xFFu, rtRay);
        q.Proceed();
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
            const uint instIdx = q.CommittedInstanceID() + q.CommittedGeometryIndex();
            if (instIdx < uSceneCounts.x)
            {
                const SceneInstanceData inst = gInstanceData[instIdx];
                const PackedTransform3x4 xform = gWorldFromLocal[instIdx];
                const RayHitSurface hitSurf = reconstructRayHitSurfaceBda(
                    uGeometryPool, inst, xform, getCommittedRayHitPrimitiveIndex(q), q.CommittedTriangleBarycentrics(), false
                );
                const uint matIdx = (hitSurf.materialIndex < uSceneCounts.y) ? hitSurf.materialIndex : 0u;
                const GpuMaterial mat = gMaterialTable[matIdx];
                float3 hitN = normalize(hitSurf.worldNormal);
                if (dot(hitN, -R) < 0.0f)
                {
                    hitN = -hitN;
                }
                float3 baseCol = mat.baseColorFactor.rgb;
                if (mat.textures0.x != 0xFFFFFFFFu)
                {
                    const float3 texRgb = gBindlessTextures[NonUniformResourceIndex(mat.textures0.x)]
                                              .SampleLevel(gLinearWrapSampler, hitSurf.uv, 1.0f)
                                              .rgb;
                    baseCol *= pow(max(texRgb, 0.0f), 2.2f);
                }
                const float metallic = saturate(mat.materialParams.x);
                const float3 surfAlbedo = lerp(baseCol, baseCol * 0.35f, metallic);
                float3 emissive = mat.emissiveOcclusion.xyz;
                if (mat.textures1.x != 0xFFFFFFFFu)
                {
                    const float3 emissiveRgb = gBindlessTextures[NonUniformResourceIndex(mat.textures1.x)]
                                                   .SampleLevel(gLinearWrapSampler, hitSurf.uv, 1.0f)
                                                   .rgb;
                    emissive *= pow(max(emissiveRgb, 0.0f), 2.2f);
                }
                const float3 sunDir = normalize(uSunDirection.xyz);
                const float ndl = saturate(dot(hitN, sunDir));
                const float hemi = saturate(hitN.y * 0.5f + 0.5f);
                float3 directSun = uSunIrradiance.rgb * (ndl / 3.14159265f);
                if (ndl > 0.0f && any(uSunIrradiance.rgb > 0.0f))
                {
                    directSun *= traceGiHitSunVisibility(
                        gTLAS[NonUniformResourceIndex(uDimsAndFrame.w)], hitSurf.worldPosition, hitN, sunDir
                    );
                }
                const float3 groundAmbient = float3(0.10f, 0.09f, 0.08f) * getRelativeSkyBrightness(uSkyAndRoughness.xyz);
                const float3 skyAmbient = lerp(groundAmbient, uSkyAndRoughness.xyz, hemi) * 0.70f;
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
                radiance = min(surfAlbedo * (directSun + skyAmbient + multiBounce) + emissive, uSunIrradiance.w);
                hitT = q.CommittedRayT();
            }
        }
    }
#else
    // P5.3/P5.6 software ray-tracing fallback: Global SDF sphere trace -> Surface Cache radiance lookup.
    if (!hit && uSdfAndScParams.x > 0u)
    {
        const GlobalSdfTraceResult sdfTrace = sphereTraceGlobalSdf(
            uSdfLevels,
            uSdfAndScParams.x,
            gGlobalSdfVolume,
            gLinearWrapSampler,
            rayStart,
            R,
            0.06f,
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
            const float3 groundAmbient = float3(0.08f, 0.07f, 0.06f) * getRelativeSkyBrightness(uSkyAndRoughness.xyz);
            const float3 fallbackAmb = lerp(groundAmbient, uSkyAndRoughness.xyz, hemi) * 0.55f;
            radiance = min(max(scRad, fallbackAmb), uSunIrradiance.w);
            hitT = sdfTrace.hitT;
        }
    }
#endif

    gRawReflections[pixel] = float4(max(radiance, 0.0f), hitT);
}
