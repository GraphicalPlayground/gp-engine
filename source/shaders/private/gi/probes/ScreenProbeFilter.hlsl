// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Screen Probe Spatial Filtering & Full-Resolution Temporal Interpolation.
// - `spatialFilterCS`: bilateral 3x3 probe-to-probe filtering in the octahedral radiance atlas, repeated with wider steps.
// - `interpolateGiCS`: integrates cosine-weighted irradiance from the 4 nearest screen probes
//   using plane-distance & normal weights, then temporally filters against motion-reprojected history.

#include "/Engine/Shaders/private/deferred/HistoryReprojection.hlsli"
#include "/Engine/Shaders/private/gi/probes/ScreenProbeCommon.hlsli"

float4x4 uInvViewProj;
uint4 uScreenAndGridDims;   // xy = screen width/height, zw = probesX/probesY
uint4 uFilterAndHistory;    // x = hasHistory, y = frameIndex, z = spatialRadius, w = probes between two samples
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

// Cosine of the widest angle between a cell and a neighbor's hit seen from this probe: about the width of a cell.
static const float kMinHitAlignment = 0.9f;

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
    const int probeStep = int(max(uFilterAndHistory.w, 1u));
    // A cell this probe did not trace has no distance of its own.
    const float4 own = gProbeRadianceAtlas.Load(int3(atlasCoord, 0));
    const float centerHitT = (own.w >= 0.0f) ? own.w : kMaxHalfFloat;
    const float3 cellDirection = screenProbeOctDecode((float2(localId.xy) + 0.5f) / float(GP_SCREEN_PROBE_OCT_RES));

    float3 sumRadiance = float3(0.0f, 0.0f, 0.0f);
    float sumHitT = 0.0f;
    float sumSquaredLight = 0.0f;
    float weightSum = 0.0f;

    for (int dy = -radius; dy <= radius; ++dy)
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            const int2 nbCoord = int2(probeCoord) + int2(dx, dy) * probeStep;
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
            float w = (dx == 0 && dy == 0)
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
            if (dx != 0 || dy != 0)
            {
                // What the neighbor saw in this cell lies elsewhere from here when it is close: contact light stays local.
                const float3 toHit = nb.worldPosAndDepth.xyz + cellDirection * min(sampleVal.w, centerHitT) - centerPos;
                const float alignment = dot(toHit, cellDirection) / max(length(toHit), 1e-4f);
                w *= saturate((alignment - kMinHitAlignment) / (1.0f - kMinHitAlignment));
            }
            sumRadiance += sampleVal.rgb * w;
            sumHitT += sampleVal.w * w;
            const float light = dot(sampleVal.rgb, 1.0f);
            sumSquaredLight += light * light * w;
            weightSum += w;
        }
    }

    if (weightSum <= 1e-4f)
    {
        gFilteredProbeAtlas[atlasCoord] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }
    float4 filtered = float4(sumRadiance, sumHitT) / weightSum;
    if (probeStep > 1 && own.w >= 0.0f)
    {
        // Far probes only help where rays disagree: averaging steady light over a wide area would blur its shape.
        const float mean = dot(filtered.rgb, 1.0f);
        const float relativeVariance = max(sumSquaredLight / weightSum - mean * mean, 0.0f) / max(mean * mean, 1e-12f);
        filtered = lerp(own, filtered, saturate(relativeVariance));
    }
    gFilteredProbeAtlas[atlasCoord] = filtered;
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
[[vk::binding(9)]] Texture2D<float4> gMetallicRoughness;
[[vk::binding(10)]] Texture2D<float4> gPrevRoughSpecular;
[[vk::binding(11)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutRoughSpecular;

// Sharpest lobe the coarse cells can hold: smoother surfaces trace their own reflection rays.
static const float kMinLobeRoughness = 0.3f;

static const uint kCellCount = GP_SCREEN_PROBE_OCT_RES * GP_SCREEN_PROBE_OCT_RES;
/// Four directions per cell, because the horizon cuts through cells: their middle alone says all or nothing. `w` is the
/// solid angle they stand for. The same for every pixel, so a tile computes them once.
groupshared float4 gsCellDirections[kCellCount * 4u];

[numthreads(8, 8, 1)]
[numthreads(8, 8, 1)]
void interpolateGiCS(uint3 dispatchId : SV_DispatchThreadID, uint localIndex : SV_GroupIndex)
{
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        const float2 cell = float2(localIndex % GP_SCREEN_PROBE_OCT_RES, localIndex / GP_SCREEN_PROBE_OCT_RES);
        const float2 offset = float2((corner & 1u) != 0u ? 0.75f : 0.25f, (corner & 2u) != 0u ? 0.75f : 0.25f);
        const float3 direction = screenProbeOctDecode((cell + offset) / float(GP_SCREEN_PROBE_OCT_RES));
        gsCellDirections[localIndex * 4u + corner] = float4(direction, getScreenProbeCosineWeight(direction, direction));
    }
    GroupMemoryBarrierWithGroupSync();

    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uScreenAndGridDims.x || pixel.y >= uScreenAndGridDims.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 1e-6f)
    {
        gOutDiffuseGi[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gOutRoughSpecular[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float2 screenSize = float2(uScreenAndGridDims.xy);
    const float3 worldPos = reconstructWorldPosition(pixel, screenSize, depth, uInvViewProj);
    const float3 normal = normalize(gWorldNormal.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);

    // Toward the camera: from the surface to where the pixel's ray crosses the near plane.
    const float3 V = normalize(reconstructWorldPosition(pixel, screenSize, 1.0f, uInvViewProj) - worldPos);
    const float NoV = max(dot(normal, V), 1e-3f);
    const float lobeRoughness = max(gMetallicRoughness.Load(int3(pixel, 0)).y, kMinLobeRoughness);
    const float alpha = lobeRoughness * lobeRoughness;
    const float alphaSquared = alpha * alpha;

    // Bilinearly gather from the 2x2 enclosing screen probes weighted by plane-distance & normal.
    const float2 probeSpace = (float2(pixel) + 0.5f) / float(GP_SCREEN_PROBE_SPACING) - 0.5f;
    const int2 baseProbe = int2(floor(probeSpace));
    const float2 fracProbe = frac(probeSpace);

    uint2 probeCells[4];
    float probeWeights[4];
    [unroll]
    for (uint i = 0u; i < 4u; ++i)
    {
        const int2 offset = int2(i & 1u, i >> 1u);
        const int2 pCoord = clamp(baseProbe + offset, int2(0, 0), int2(uScreenAndGridDims.zw) - 1);
        const ScreenProbeHeaderGpu probe = gUniformProbes[uint(pCoord.y) * uScreenAndGridDims.z + uint(pCoord.x)];
        probeCells[i] = uint2(pCoord) * GP_SCREEN_PROBE_OCT_RES;
        probeWeights[i] = 0.0f;
        if (probe.worldPosAndDepth.w > 1e-6f)
        {
            const float bilinearW = ((offset.x == 0) ? (1.0f - fracProbe.x) : fracProbe.x) *
                                    ((offset.y == 0) ? (1.0f - fracProbe.y) : fracProbe.y);
            const float geoW = computeProbeBilateralWeight(
                worldPos, normal, probe.worldPosAndDepth.xyz, normalize(probe.normalAndPackedCoord.xyz),
                uBlendAndClamp.y * 4.0f, uBlendAndClamp.z
            );
            probeWeights[i] = bilinearW * max(geoW, 1e-3f);
        }
    }

    // Every probe gathers with the pixel's own normal, so one weight per cell serves all four.
    float4 probeIrradiance[4] = {
        float4(0.0f, 0.0f, 0.0f, 0.0f), float4(0.0f, 0.0f, 0.0f, 0.0f),
        float4(0.0f, 0.0f, 0.0f, 0.0f), float4(0.0f, 0.0f, 0.0f, 0.0f)
    };
    // The same light seen through the reflection lobe: rough metal shows where light comes from, not only how much.
    float4 probeSpecular[4] = probeIrradiance;
    for (uint cellIndex = 0u; cellIndex < kCellCount; ++cellIndex)
    {
        float weight = 0.0f;
        float lobeWeight = 0.0f;
        [unroll]
        for (uint corner = 0u; corner < 4u; ++corner)
        {
            const float4 direction = gsCellDirections[cellIndex * 4u + corner];
            const float NoL = saturate(dot(normal, direction.xyz));
            weight += NoL * direction.w;
            // GGX distribution and approximate Smith visibility, without the factors every direction shares.
            const float cosSum = NoV + NoL;
            const float NoHSquared = cosSum * cosSum / max(2.0f + 2.0f * dot(V, direction.xyz), 1e-4f);
            const float spread = NoHSquared * (alphaSquared - 1.0f) + 1.0f;
            lobeWeight += NoL * direction.w / (spread * spread * lerp(2.0f * NoL * NoV, cosSum, alpha));
        }
        if (weight <= 0.0f)
        {
            continue;
        }
        const uint2 cell = uint2(cellIndex % GP_SCREEN_PROBE_OCT_RES, cellIndex / GP_SCREEN_PROBE_OCT_RES);
        [unroll]
        for (uint i = 0u; i < 4u; ++i)
        {
            const float4 light = gFilteredProbeAtlas.Load(int3(probeCells[i] + cell, 0));
            if (light.w >= 0.0f)
            {
                const float4 radiance = float4(light.rgb / kGiStorageScale, 1.0f);
                probeIrradiance[i] += radiance * weight;
                probeSpecular[i] += radiance * lobeWeight;
            }
        }
    }

    float3 accumIrradiance = float3(0.0f, 0.0f, 0.0f);
    float3 accumSpecular = float3(0.0f, 0.0f, 0.0f);
    float totalWeight = 0.0f;
    [unroll]
    for (uint i = 0u; i < 4u; ++i)
    {
        accumIrradiance += probeIrradiance[i].rgb / max(probeIrradiance[i].w, 1e-4f) * probeWeights[i];
        accumSpecular += probeSpecular[i].rgb / max(probeSpecular[i].w, 1e-6f) * probeWeights[i];
        totalWeight += probeWeights[i];
    }

    float3 currentGi = (totalWeight > 1e-5f) ? (accumIrradiance / totalWeight) : float3(0.0f, 0.0f, 0.0f);
    float3 currentSpecular = (totalWeight > 1e-5f) ? (accumSpecular / totalWeight) : float3(0.0f, 0.0f, 0.0f);

    // Temporal accumulation with motion-vector reprojection (`velocity = currentUV - prevUV`).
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
            // Light far from the history only shortens it: clamping the history to one noisy frame would darken the mean.
            const bool hasLightChanged = any(prevGi < clampMin) || any(prevGi > clampMax);
            const float speed = length(motion);
            const float motionBoost = saturate(speed * 16.0f);
            const bool isStill = speed < 1e-4f;
            const float maxFrames = hasLightChanged ? kChangedFrames : kMaxStillFrames;
            frameCount = min(prevGiAndCount.w + 1.0f, isStill ? maxFrames : kMovingFrames);
            const float baseAlpha = isStill ? (1.0f / frameCount) : saturate(uBlendAndClamp.x);
            const float blend = lerp(baseAlpha, 0.75f, motionBoost);
            currentGi = lerp(prevGi, currentGi, blend);
            currentSpecular = lerp(gPrevRoughSpecular.Load(int3(prevPixel, 0)).rgb, currentSpecular, blend);
        }
    }

    gOutDiffuseGi[pixel] = float4(max(currentGi, 0.0f), frameCount);
    gOutRoughSpecular[pixel] = float4(max(currentSpecular, 0.0f), 1.0f);
}

#endif
