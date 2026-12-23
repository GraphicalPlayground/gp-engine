// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map Shadow-Map Ray-Tracing (SMRT) projection pass (P4.6):
//   Marches a Vogel-disk cone of rays from each visible scene-depth pixel toward the light source in virtual shadow
//   map space, testing against the combined (max Reverse-Z) dynamic + static physical page slices. Closer occluders
//   are intersected only at small ray distances `t` (tight contact shadow), while farther occluders are intersected
//   out to larger `t` (wide, soft penumbra).
//   With `GP_GI_ENABLE_HWRT`, pixels that no clipmap level covers trace one ray toward the sun instead.

#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"
#if defined(GP_GI_ENABLE_HWRT)
#include "/Engine/Shaders/private/gi/tracing/GiRaySunVisibility.hlsli"
#endif

float4x4 uInvViewProj;
float4 uLightDirAndPenumbra;   // xyz: unit light direction, w: maxPenumbraUv.
float4 uSmrtParams;            // x: rayMaxDepthDelta, y: depthBias, z: rayCount, w: stepsPerRay.
uint4 uTargetParams;           // x: width, y: height, z: vsmId, w: atlasPagesX.
uint4 uPoolParams;             // x: sliceCount, y: useNoise (0 or 1), z: frameIndex, w: clipmapCount (0 = single vsmId).
uint4 uRayParams;              // x: bindless TLAS index, 0xFFFFFFFF without rays, yzw: unused.

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] StructuredBuffer<VsmProjectionData> gVsmProjections;
[[vk::binding(3)]] StructuredBuffer<uint> gVsmPageTable;
[[vk::binding(4)]] Texture2DArray<uint> gPhysicalPagePool;
[[vk::binding(5)]] [[vk::image_format("r16f")]] RWTexture2D<float> gOutShadowMask;
#if defined(GP_GI_ENABLE_HWRT)
[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[] : register(t6, space5);
#endif

float vsmInterleavedGradientNoise(float2 pixelCoord, uint frameIndex)
{
    const float2 p = pixelCoord + float(frameIndex & 63u) * float2(5.588238f, 5.588238f);
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

float2 vsmVogelDiskSample(uint sampleIndex, uint sampleCount, float angleOffset)
{
    const float goldenAngle = 2.39996323f;
    const float r = sqrt((float(sampleIndex) + 0.5f) / max(float(sampleCount), 1.0f));
    const float theta = float(sampleIndex) * goldenAngle + angleOffset;
    float s = 0.0f;
    float c = 0.0f;
    sincos(theta, s, c);
    return float2(c, s) * r;
}

float3 reconstructWorldPosition(uint2 pixelCoord, float depth, uint2 targetSize)
{
    const float2 uv = (float2(pixelCoord) + 0.5f) / float2(targetSize);
    const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    const float4 worldH = mul(uInvViewProj, float4(ndc, depth, 1.0f));
    return worldH.xyz / max(abs(worldH.w), 1.0e-6f);
}

bool isPageReadable(VsmProjectionData proj, float2 page)
{
    if (any(page < 0.0f) || any(page >= float(GP_VSM_PAGE_TABLE_DIM)))
    {
        return false;
    }
    return isVsmPageReadable(gVsmPageTable[proj.pageTableOffset + uint(page.y) * GP_VSM_PAGE_TABLE_DIM + uint(page.x)]);
}

[numthreads(8, 8, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint width = uTargetParams.x;
    const uint height = uTargetParams.y;
    if (dtid.x >= width || dtid.y >= height)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(int2(dtid.xy), 0));
    if (depth <= 0.0f)
    {
        gOutShadowMask[dtid.xy] = 1.0f;
        return;
    }

    const float3 worldPos = reconstructWorldPosition(dtid.xy, depth, uint2(width, height));
    const uint clipmapCount = uPoolParams.w;
    VsmProjectionData proj;
    float3 uvd = float3(-1.0f, -1.0f, -1.0f);
    bool foundPage = false;

    if (clipmapCount == 0u)
    {
        // Single-VSM mode (unit tests and local-light projection).
        proj = gVsmProjections[uTargetParams.z];
        uvd = vsmProjectWorldToVirtualUvDepth(proj, worldPos);
        if (uvd.x < 0.0f || uvd.x >= 1.0f || uvd.y < 0.0f || uvd.y >= 1.0f || uvd.z <= 0.0f || uvd.z >= 1.0f)
        {
            gOutShadowMask[dtid.xy] = 1.0f;
            return;
        }
        foundPage = true;
    }
    else
    {
        // Multi-clipmap directional sun mode: pick the finest clipmap level with a drawn page covering worldPos.
        const uint maxPage = GP_VSM_PAGE_TABLE_DIM - 1u;
        for (uint level = 0u; level < clipmapCount; ++level)
        {
            const VsmProjectionData candidate = gVsmProjections[level];
            const float3 candUvd = vsmProjectWorldToVirtualUvDepth(candidate, worldPos);
            if (candUvd.x >= 0.0f && candUvd.x < 1.0f && candUvd.y >= 0.0f && candUvd.y < 1.0f &&
                candUvd.z > 0.0f && candUvd.z < 1.0f)
            {
                const uint2 pageCoord =
                    min(uint2(candUvd.xy * float(GP_VSM_PAGE_TABLE_DIM)), uint2(maxPage, maxPage));
                const uint entry =
                    gVsmPageTable[candidate.pageTableOffset + pageCoord.y * GP_VSM_PAGE_TABLE_DIM + pageCoord.x];
                if (isVsmPageReadable(entry))
                {
                    proj = candidate;
                    uvd = candUvd;
                    foundPage = true;
                    break;
                }
            }
        }
        if (!foundPage)
        {
#if defined(GP_GI_ENABLE_HWRT)
            // Only past the last level: nearer pixels wait a few frames for their page, and cascades cover them.
            const float3 lastUvd = vsmProjectWorldToVirtualUvDepth(gVsmProjections[clipmapCount - 1u], worldPos);
            const bool isPastClipmaps = any(lastUvd <= 0.0f) || any(lastUvd >= 1.0f);
            if (uRayParams.x != 0xFFFFFFFFu && isPastClipmaps)
            {
                // The raster and the traced mesh differ by about a pixel of detail: start that far above the surface.
                const float3 neighbor = reconstructWorldPosition(dtid.xy + uint2(1u, 0u), depth, uint2(width, height));
                const float3 toLight = uLightDirAndPenumbra.xyz;
                gOutShadowMask[dtid.xy] = traceGiHitSunVisibility(
                    gTLAS[NonUniformResourceIndex(uRayParams.x)],
                    worldPos + toLight * (2.0f * length(neighbor - worldPos)),
                    toLight,
                    toLight
                );
                return;
            }
#endif
            // Sentinel (< 0): pixel falls outside allocated VSM clipmaps; shading falls back seamlessly to CSM.
            gOutShadowMask[dtid.xy] = -1.0f;
            return;
        }
    }

    // The parameters are fractions of the finest level's extent. Every level gets the same world size, or neighboring
    // pages of different levels show as squares of other softness.
    const float levelScale =
        (clipmapCount == 0u) ? 1.0f : (gVsmProjections[0].worldCenterExtent.w / max(proj.worldCenterExtent.w, 1.0e-4f));
    const float maxPenumbraUv = max(uLightDirAndPenumbra.w, 0.0f) * levelScale;
    const float rayMaxDepthDelta = max(uSmrtParams.x, 1.0e-4f) * levelScale;
    // Coarse texels span more depth: keep at least a quarter of the bias relative to the level.
    const float depthBias = uSmrtParams.y * max(levelScale, 0.25f);

    // A page that is not drawn counts as lit. Where the rays can reach one, keep them in the receiver's page: they span
    // far less than a page, so they reach at most one neighbor per axis.
    float2 minSampleUv = float2(-1.0f, -1.0f);
    float2 maxSampleUv = float2(2.0f, 2.0f);
    if (clipmapCount != 0u)
    {
        const float2 receiverPage = floor(uvd.xy * float(GP_VSM_PAGE_TABLE_DIM));
        const float2 inPage = frac(uvd.xy * float(GP_VSM_PAGE_TABLE_DIM));
        const float2 toNeighbor = float2((inPage.x < 0.5f) ? -1.0f : 1.0f, (inPage.y < 0.5f) ? -1.0f : 1.0f);
        const float2 neighborPage =
            floor((uvd.xy + toNeighbor * maxPenumbraUv) * float(GP_VSM_PAGE_TABLE_DIM));
        const float halfTexel = 0.5f / float(GP_VSM_VIRTUAL_RES);
        const float2 pageMinUv = receiverPage / float(GP_VSM_PAGE_TABLE_DIM) + halfTexel;
        const float2 pageMaxUv = (receiverPage + 1.0f) / float(GP_VSM_PAGE_TABLE_DIM) - halfTexel;
        if (neighborPage.x != receiverPage.x && !isPageReadable(proj, float2(neighborPage.x, receiverPage.y)))
        {
            minSampleUv.x = pageMinUv.x;
            maxSampleUv.x = pageMaxUv.x;
        }
        if (neighborPage.y != receiverPage.y && !isPageReadable(proj, float2(receiverPage.x, neighborPage.y)))
        {
            minSampleUv.y = pageMinUv.y;
            maxSampleUv.y = pageMaxUv.y;
        }
    }
    const uint rayCount = max(uint(uSmrtParams.z + 0.5f), 1u);
    const uint stepsPerRay = max(uint(uSmrtParams.w + 0.5f), 1u);
    const uint atlasPagesX = max(uTargetParams.w, 1u);
    const uint sliceCount = max(uPoolParams.x, 1u);

    const float angleOffset =
        (uPoolParams.y != 0u) ? (vsmInterleavedGradientNoise(float2(dtid.xy), uPoolParams.z) * 6.2831853f) : 0.0f;

    uint occludedRays = 0u;
    for (uint r = 0u; r < rayCount; ++r)
    {
        const float2 diskOffset = vsmVogelDiskSample(r, rayCount, angleOffset);
        bool hitOccluder = false;
        for (uint s = 0u; s < stepsPerRay; ++s)
        {
            const float t = (float(s) + 0.5f) / float(stepsPerRay);
            const float2 sampleUv = clamp(uvd.xy + diskOffset * (maxPenumbraUv * t), minSampleUv, maxSampleUv);
            const float rayDepth = uvd.z + rayMaxDepthDelta * t;
            const float storedDepth = vsmSamplePhysicalDepthCombined(
                gVsmPageTable, gPhysicalPagePool, atlasPagesX, sliceCount, proj, sampleUv
            );
            // Reverse-Z: larger depth is closer to light. Hit if stored occluder is closer than the ray at step `t`.
            if (storedDepth > rayDepth + depthBias)
            {
                hitOccluder = true;
                break;
            }
        }
        if (hitOccluder)
        {
            ++occludedRays;
        }
    }

    gOutShadowMask[dtid.xy] = 1.0f - (float(occludedRays) / float(rayCount));
}
