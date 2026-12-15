// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map Shadow-Map Ray-Tracing (SMRT) projection pass (P4.6):
//   Marches a Vogel-disk cone of rays from each visible scene-depth pixel toward the light source in virtual shadow
//   map space, testing against the combined (max Reverse-Z) dynamic + static physical page slices. Closer occluders
//   are intersected only at small ray distances `t` (tight contact shadow), while farther occluders are intersected
//   out to larger `t` (wide, soft penumbra).

#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

float4x4 uInvViewProj;
float4 uLightDirAndPenumbra;   // xyz: unit light direction, w: maxPenumbraUv.
float4 uSmrtParams;            // x: rayMaxDepthDelta, y: depthBias, z: rayCount, w: stepsPerRay.
uint4 uTargetParams;           // x: width, y: height, z: vsmId, w: atlasPagesX.
uint4 uPoolParams;             // x: sliceCount, y: useNoise (0 or 1), z: frameIndex, w: clipmapCount (0 = single vsmId).

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] StructuredBuffer<VsmProjectionData> gVsmProjections;
[[vk::binding(3)]] StructuredBuffer<uint> gVsmPageTable;
[[vk::binding(4)]] Texture2DArray<uint> gPhysicalPagePool;
[[vk::binding(5)]] RWTexture2D<float> gOutShadowMask;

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
        // Multi-clipmap directional sun mode: pick the finest clipmap level with an allocated page covering worldPos.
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
                if (isVsmPageAllocated(entry))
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
            // Sentinel (< 0): pixel falls outside allocated VSM clipmaps; shading falls back seamlessly to CSM.
            gOutShadowMask[dtid.xy] = -1.0f;
            return;
        }
    }

    const float maxPenumbraUv = max(uLightDirAndPenumbra.w, 0.0f);
    const float rayMaxDepthDelta = max(uSmrtParams.x, 1.0e-4f);
    const float depthBias = uSmrtParams.y;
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
            const float2 sampleUv = uvd.xy + diskOffset * (maxPenumbraUv * t);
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
