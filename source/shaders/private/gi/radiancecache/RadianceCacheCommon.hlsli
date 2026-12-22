// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_RADIANCE_CACHE_COMMON_HLSLI
#define GP_RADIANCE_CACHE_COMMON_HLSLI

#include "/Engine/Shaders/private/gi/clipmaps/Clipmap3D.hlsli"

#define GP_RADIANCE_CACHE_OCT_RES 8u
#define GP_RADIANCE_CACHE_MAX_LEVELS 4u

/// @brief GPU-visible clipmap and trace constants mirroring `RadianceCacheParamsGpu` (304 bytes).
struct RadianceCacheParamsGpu
{
    Clipmap3DLevelParams levels[GP_RADIANCE_CACHE_MAX_LEVELS];
    uint4 gridAndFrame;   ///< x = gridRes, y = levelCount, z = atlasProbesX, w = frameIndex.
    float4 skyAndBlend;   ///< xyz = sky radiance, w = temporal blend alpha.
    float4 groundRadiance; ///< xyz = radiance of the far ground, w = unused.
};

/// @brief Encodes a unit 3D direction to `[0, 1]^2` octahedral coordinates.
float2 rcOctEncode(float3 dir)
{
    float l1 = abs(dir.x) + abs(dir.y) + abs(dir.z);
    float2 p = dir.xy / max(l1, 1e-6f);
    if (dir.z < 0.0f)
    {
        float2 s = float2((p.x >= 0.0f) ? 1.0f : -1.0f, (p.y >= 0.0f) ? 1.0f : -1.0f);
        p = (1.0f - abs(p.yx)) * s;
    }
    return p * 0.5f + 0.5f;
}

/// @brief Decodes `[0, 1]^2` octahedral coordinates to a unit 3D direction.
float3 rcOctDecode(float2 octUv)
{
    float2 f = octUv * 2.0f - 1.0f;
    float3 n = float3(f.x, f.y, 1.0f - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.x += (n.x >= 0.0f) ? -t : t;
    n.y += (n.y >= 0.0f) ? -t : t;
    return normalize(n);
}

/// @brief Maps a physical toroidal voxel `(px, py, pz)` in clipmap `level` to its 2D probe atlas tile coordinate.
uint2 rcPhysicalVoxelToAtlasProbe(uint level, uint3 physVoxel, uint gridRes)
{
    return uint2(physVoxel.x + physVoxel.y * gridRes, physVoxel.z + level * gridRes);
}

/// @brief Samples long-range directional radiance from the camera-centered toroidal radiance cache clipmaps.
float3 sampleRadianceCache(
    Texture2D<float4> probeAtlas,
    RadianceCacheParamsGpu params,
    float3 worldPos,
    float3 rayDir
)
{
    const uint gridRes = params.gridAndFrame.x;
    const uint levelCount = min(params.gridAndFrame.y, GP_RADIANCE_CACHE_MAX_LEVELS);

    for (uint lvl = 0u; lvl < levelCount; ++lvl)
    {
        const Clipmap3DLevelParams lv = params.levels[lvl];
        if (clipmapContainsWorldPos(lv, worldPos, 0.5f))
        {
            const int3 logicalSigned = clipmapWorldToLogicalVoxel(lv, worldPos);
            const uint3 logicalVoxel = clamp(uint3(logicalSigned), uint3(0u, 0u, 0u), uint3(gridRes - 1u, gridRes - 1u, gridRes - 1u));
            const uint3 physVoxel = clipmapLogicalToPhysical(lv, logicalVoxel);
            const uint2 probeTile = rcPhysicalVoxelToAtlasProbe(lvl, physVoxel, gridRes);

            const float2 octUv = rcOctEncode(normalize(rayDir));
            const uint2 octTexel = min(uint2(octUv * float(GP_RADIANCE_CACHE_OCT_RES)), uint2(GP_RADIANCE_CACHE_OCT_RES - 1u, GP_RADIANCE_CACHE_OCT_RES - 1u));
            const uint2 atlasCoord = probeTile * GP_RADIANCE_CACHE_OCT_RES + octTexel;
            return probeAtlas.Load(int3(atlasCoord, 0)).rgb;
        }
    }

    return params.skyAndBlend.xyz;
}

#endif   // GP_RADIANCE_CACHE_COMMON_HLSLI
