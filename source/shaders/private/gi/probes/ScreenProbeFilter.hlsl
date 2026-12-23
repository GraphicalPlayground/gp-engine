// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Screen Probe Spatial Filtering & Full-Resolution Temporal Interpolation.
// - `spatialFilterCS`: bilateral 3x3 probe-to-probe filtering in the octahedral radiance atlas.
// - `interpolateGiCS`: integrates cosine-weighted irradiance from the 4 nearest screen probes
//   using plane-distance & normal weights, then temporally filters against motion-reprojected history.

#include "/Engine/Shaders/private/deferred/HistoryReprojection.hlsli"
#include "/Engine/Shaders/private/gi/probes/ScreenProbeCommon.hlsli"

float4x4 uInvViewProj;
uint4 uScreenAndGridDims;   // xy = screen width/height, zw = probesX/probesY
uint4 uFilterAndHistory;    // x = hasHistory, y = frameIndex, z = spatialRadius
float4 uBlendAndClamp;      // x = temporalAlpha, y = planeTolerance, z = normalMinDot, w = clampRadius
float4x4 uInvPrevViewProj;

// Frames of light a still pixel averages: probe noise drifts in patches, which a short history lets through.
static const float kMaxStillFrames = 50.0f;
// History kept when the light changes, so old light leaves quickly.
static const float kChangedFrames = 12.0f;
// Weight, in frames, of what was gathered in motion once the pixel stops.
static const float kMovingFrames = 4.0f;

#if defined(GP_PROBE_ENTRY_SPATIAL_FILTER)

[[vk::binding(1)]] StructuredBuffer<ScreenProbeHeaderGpu> gUniformProbes;
[[vk::binding(2)]] Texture2D<float4> gProbeRadianceAtlas;
[[vk::binding(3)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gFilteredProbeAtlas;

[numthreads(GP_SCREEN_PROBE_OCT_RES, GP_SCREEN_PROBE_OCT_RES, 1)]
void spatialFilterCS(uint3 groupId : SV_GroupID, uint3 localId : SV_GroupThreadID)
{
    const uint2 probeCoord = groupId.xy;
    if (probeCoord.x >= uScreenAndGridDims.z || probeCoord.y >= uScreenAndGridDims.w)
    {
        return;
    }

    const uint2 atlasCoord = probeCoord * GP_SCREEN_PROBE_OCT_RES + localId.xy;
    const uint probeIndex = probeCoord.y * uScreenAndGridDims.z + probeCoord.x;
    const ScreenProbeHeaderGpu center = gUniformProbes[probeIndex];
    if (center.worldPosAndDepth.w <= 1e-6f)
    {
        gFilteredProbeAtlas[atlasCoord] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float3 centerPos = center.worldPosAndDepth.xyz;
    const float3 centerNormal = normalize(center.normalAndPackedCoord.xyz);
    const int radius = int(min(uFilterAndHistory.z, 2u));

    float3 sumRadiance = float3(0.0f, 0.0f, 0.0f);
    float sumHitT = 0.0f;
    float weightSum = 0.0f;

    for (int dy = -radius; dy <= radius; ++dy)
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            const int2 nbCoord = int2(probeCoord) + int2(dx, dy);
            if (nbCoord.x < 0 || nbCoord.y < 0 || nbCoord.x >= int(uScreenAndGridDims.z) ||
                nbCoord.y >= int(uScreenAndGridDims.w))
            {
                continue;
            }
            const uint nbIndex = uint(nbCoord.y) * uScreenAndGridDims.z + uint(nbCoord.x);
            const ScreenProbeHeaderGpu nb = gUniformProbes[nbIndex];
            if (nb.worldPosAndDepth.w <= 1e-6f)
            {
                continue;
            }
            const float w = (dx == 0 && dy == 0)
                                ? 1.0f
                                : computeProbeBilateralWeight(
                                      centerPos,
                                      centerNormal,
                                      nb.worldPosAndDepth.xyz,
                                      normalize(nb.normalAndPackedCoord.xyz),
                                      uBlendAndClamp.y * 4.0f,
                                      uBlendAndClamp.z
                                  );
            if (w <= 1e-4f)
            {
                continue;
            }
            const float4 sampleVal = gProbeRadianceAtlas.Load(int3(uint2(nbCoord) * GP_SCREEN_PROBE_OCT_RES + localId.xy, 0));
            if (sampleVal.w < 0.0f)
            {
                continue;   // Below that probe's surface: not traced.
            }
            sumRadiance += sampleVal.rgb * w;
            sumHitT += sampleVal.w * w;
            weightSum += w;
        }
    }

    gFilteredProbeAtlas[atlasCoord] =
        (weightSum > 1e-4f) ? (float4(sumRadiance, sumHitT) / weightSum) : float4(0.0f, 0.0f, 0.0f, -1.0f);
}

#else

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gWorldNormal;
[[vk::binding(3)]] Texture2D<float2> gVelocity;
[[vk::binding(4)]] StructuredBuffer<ScreenProbeHeaderGpu> gUniformProbes;
[[vk::binding(5)]] Texture2D<float4> gFilteredProbeAtlas;
[[vk::binding(6)]] Texture2D<float4> gPrevDiffuseGi;
[[vk::binding(7)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutDiffuseGi;
[[vk::binding(8)]] Texture2D<float> gPrevSceneDepth;

/// @brief Integrates cosine-weighted diffuse irradiance from one probe's 8x8 octahedral cell.
float3 integrateProbeIrradiance(uint2 probeCoord, float3 surfaceNormal)
{
    float3 irradiance = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    const uint2 baseCoord = probeCoord * GP_SCREEN_PROBE_OCT_RES;

    for (uint y = 0u; y < GP_SCREEN_PROBE_OCT_RES; ++y)
    {
        for (uint x = 0u; x < GP_SCREEN_PROBE_OCT_RES; ++x)
        {
            const float2 octUv = (float2(x, y) + 0.5f) / float(GP_SCREEN_PROBE_OCT_RES);
            const float3 dir = screenProbeOctDecode(octUv);
            const float ndl = saturate(dot(surfaceNormal, dir));
            if (ndl > 0.0f)
            {
                const float4 cell = gFilteredProbeAtlas.Load(int3(baseCoord + uint2(x, y), 0));
                if (cell.w >= 0.0f)
                {
                    irradiance += cell.rgb * ndl;
                    weightSum += ndl;
                }
            }
        }
    }
    return (weightSum > 1e-4f) ? (irradiance / weightSum) : float3(0.0f, 0.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void interpolateGiCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uScreenAndGridDims.x || pixel.y >= uScreenAndGridDims.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 1e-6f)
    {
        gOutDiffuseGi[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float2 screenSize = float2(uScreenAndGridDims.xy);
    const float3 worldPos = reconstructWorldPosition(pixel, screenSize, depth, uInvViewProj);
    const float3 normal = normalize(gWorldNormal.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);

    // Bilinearly gather from the 2x2 enclosing screen probes weighted by plane-distance & normal.
    const float2 probeSpace = (float2(pixel) + 0.5f) / float(GP_SCREEN_PROBE_SPACING) - 0.5f;
    const int2 baseProbe = int2(floor(probeSpace));
    const float2 fracProbe = frac(probeSpace);

    float3 accumIrradiance = float3(0.0f, 0.0f, 0.0f);
    float totalWeight = 0.0f;

    [unroll]
    for (int dy = 0; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = 0; dx <= 1; ++dx)
        {
            const int2 pCoord = clamp(baseProbe + int2(dx, dy), int2(0, 0), int2(uScreenAndGridDims.zw) - 1);
            const uint pIndex = uint(pCoord.y) * uScreenAndGridDims.z + uint(pCoord.x);
            const ScreenProbeHeaderGpu probe = gUniformProbes[pIndex];
            if (probe.worldPosAndDepth.w <= 1e-6f)
            {
                continue;
            }
            const float bilinearW = ((dx == 0) ? (1.0f - fracProbe.x) : fracProbe.x) *
                                    ((dy == 0) ? (1.0f - fracProbe.y) : fracProbe.y);
            const float geoW = computeProbeBilateralWeight(
                worldPos, normal, probe.worldPosAndDepth.xyz, normalize(probe.normalAndPackedCoord.xyz),
                uBlendAndClamp.y * 4.0f, uBlendAndClamp.z
            );
            const float w = bilinearW * max(geoW, 1e-3f);
            accumIrradiance += integrateProbeIrradiance(uint2(pCoord), normal) * w;
            totalWeight += w;
        }
    }

    float3 currentGi = (totalWeight > 1e-5f) ? (accumIrradiance / totalWeight) : float3(0.0f, 0.0f, 0.0f);

    // Temporal accumulation with motion-vector reprojection (`velocity = currentUV - prevUV`) and soft clamping.
    // Alpha counts the frames a pixel has averaged.
    float frameCount = 1.0f;
    if (uFilterAndHistory.x != 0u)
    {
        const float2 uv = (float2(pixel) + 0.5f) / screenSize;
        const float2 motion = gVelocity.Load(int3(pixel, 0));
        int2 prevPixel;
        if (findPreviousSurfacePixel(
                uv - motion, screenSize, worldPos, normal, gPrevSceneDepth, uInvPrevViewProj, prevPixel
            ))
        {
            const float4 prevGiAndCount = gPrevDiffuseGi.Load(int3(prevPixel, 0));
            const float3 prevGi = prevGiAndCount.rgb;
            const float3 clampMin = currentGi * 0.25f;
            const float3 clampMax = currentGi * uBlendAndClamp.w + 0.0005f;
            const float3 clampedPrev = clamp(prevGi, clampMin, clampMax);
            const float speed = length(motion);
            const float motionBoost = saturate(speed * 16.0f);
            const bool isStill = speed < 1e-4f;
            const float maxFrames = all(clampedPrev == prevGi) ? kMaxStillFrames : kChangedFrames;
            frameCount = min(prevGiAndCount.w + 1.0f, isStill ? maxFrames : kMovingFrames);
            const float baseAlpha = isStill ? (1.0f / frameCount) : saturate(uBlendAndClamp.x);
            const float alpha = lerp(baseAlpha, 0.75f, motionBoost);
            currentGi = lerp(clampedPrev, currentGi, alpha);
        }
    }

    gOutDiffuseGi[pixel] = float4(max(currentGi, 0.0f), frameCount);
}

#endif
