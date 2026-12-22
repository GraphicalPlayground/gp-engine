// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.2 World Radiance Cache Probe Tracing.
// Each 8x8 threadgroup updates one toroidal world-space probe's 8x8 octahedral radiance map.
// Evaluates world-anchored environment / bounce radiance so probes remain stable under camera motion.

#include "/Engine/Shaders/private/gi/radiancecache/RadianceCacheCommon.hlsli"

RadianceCacheParamsGpu uParams;

[[vk::binding(1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gProbeRadianceAtlas;

[numthreads(GP_RADIANCE_CACHE_OCT_RES, GP_RADIANCE_CACHE_OCT_RES, 1)]
void traceWorldProbesCS(uint3 groupId : SV_GroupID, uint3 localId : SV_GroupThreadID)
{
    const uint gridRes = max(uParams.gridAndFrame.x, 1u);
    const uint levelCount = min(uParams.gridAndFrame.y, GP_RADIANCE_CACHE_MAX_LEVELS);
    const uint probesX = gridRes * gridRes;
    const uint probesY = gridRes * levelCount;
    if (groupId.x >= probesX || groupId.y >= probesY)
    {
        return;
    }

    const uint level = groupId.y / gridRes;
    const uint physZ = groupId.y % gridRes;
    const uint physY = groupId.x / gridRes;
    const uint physX = groupId.x % gridRes;

    const Clipmap3DLevelParams lv = uParams.levels[level];
    const uint3 scrollMod = uint3(lv.toroidalOrigin.xyz);
    const uint3 physVoxel = uint3(physX, physY, physZ);
    const uint3 logicalVoxel = (physVoxel + gridRes - (scrollMod % gridRes)) % gridRes;
    const float3 probeWorldPos = clipmapLogicalVoxelToWorldCenter(lv, logicalVoxel);

    const float2 octUv = (float2(localId.xy) + 0.5f) / float(GP_RADIANCE_CACHE_OCT_RES);
    const float3 rayDir = rcOctDecode(octUv);

    // World-anchored directional radiance (upper hemisphere sky + lower hemisphere far ground),
    // invariant to camera position so toroidal clipmap queries stay rock-solid during camera motion.
    // A real horizon is sharp: a wide blend lights walls and streets with a far ground they cannot see.
    const float upFactor = saturate(rayDir.y * 4.0f + 0.5f);
    const float3 worldTint = 0.85f + 0.15f * sin(probeWorldPos * 0.05f);
    const float3 sampledRadiance = lerp(uParams.groundRadiance.xyz, uParams.skyAndBlend.xyz, upFactor) * worldTint;

    const uint2 atlasCoord = groupId.xy * GP_RADIANCE_CACHE_OCT_RES + localId.xy;
    if (uParams.gridAndFrame.w == 0u)
    {
        gProbeRadianceAtlas[atlasCoord] = float4(sampledRadiance, 1.0f);
    }
    else
    {
        const float3 prev = gProbeRadianceAtlas[atlasCoord].rgb;
        const float3 blended = lerp(prev, sampledRadiance, saturate(uParams.skyAndBlend.w));
        gProbeRadianceAtlas[atlasCoord] = float4(blended, 1.0f);
    }
}
