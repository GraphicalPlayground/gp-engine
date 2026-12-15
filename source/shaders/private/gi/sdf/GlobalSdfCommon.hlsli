// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_GLOBAL_SDF_COMMON_HLSLI
#define GP_GI_GLOBAL_SDF_COMMON_HLSLI

#include "/Engine/Shaders/private/gi/clipmaps/Clipmap3D.hlsli"

#define GP_MESH_SDF_BRICK_DIM 8u
#define GP_MESH_SDF_INVALID_BRICK 0xFFFFFFFFu
#define GP_MESH_SDF_SOLID_INSIDE_BRICK 0xFFFFFFFEu

/// @brief GPU-visible per-mesh SDF descriptor (48 bytes, mirrors `MeshSdfGpuHeader` in `MeshSdfTypes.hpp`).
struct MeshSdfGpuHeader
{
    float4 localBoundsMinAndBand;     ///< xyz = local AABB min, w = narrowBandHalfWidth.
    float4 localBoundsMaxAndVoxel;    ///< xyz = local AABB max, w = mip-0 voxel size.
    uint4 brickCountAndIndirection;   ///< xyz = mip-0 brick counts, w = first indirection index.
};

/// @brief GPU-visible scene instance record for Global SDF composition (80 bytes, mirrors `GlobalSdfInstanceGpu`).
struct GlobalSdfInstanceGpu
{
    float4 localFromWorldRow0;
    float4 localFromWorldRow1;
    float4 localFromWorldRow2;
    float3 worldBoundsMin;
    float localToWorldScale;
    float3 worldBoundsMax;
    uint meshSdfIndex;
};

/// @brief Result of sphere-tracing the Global SDF clipmaps.
struct GlobalSdfTraceResult
{
    bool hit;
    float hitT;
    float3 hitPos;
    float3 hitNormal;
    uint steps;
};

/// @brief Transforms a world-space point into instance local space via `GlobalSdfInstanceGpu::localFromWorld`.
float3 transformWorldToInstanceLocal(GlobalSdfInstanceGpu inst, float3 worldPos)
{
    float4 p = float4(worldPos, 1.0f);
    return float3(
        dot(inst.localFromWorldRow0, p),
        dot(inst.localFromWorldRow1, p),
        dot(inst.localFromWorldRow2, p)
    );
}

/// @brief Computes unsigned Euclidean distance from `p` to AABB `[bMin, bMax]` (`0` when inside).
float distanceToAabb(float3 p, float3 bMin, float3 bMax)
{
    float3 d = max(max(bMin - p, p - bMax), 0.0f);
    return length(d);
}

/// @brief Samples a per-mesh sparse `8^3` brick SDF from the global 3D brick atlas.
/// @details Uses brick-clamped UVW coordinates `[0.5, 7.5]` inside each `8^3` brick slot so hardware trilinear
///          filtering never bleeds across neighboring bricks in the atlas.
float sampleMeshSdfBrickAtlas(
    MeshSdfGpuHeader header,
    float3 localPos,
    StructuredBuffer<uint> indirectionTable,
    Texture3D<float> brickAtlas,
    SamplerState linearClampSampler,
    uint atlasEdgeBricks
)
{
    float3 bMin = header.localBoundsMinAndBand.xyz;
    float3 bMax = header.localBoundsMaxAndVoxel.xyz;
    float band = header.localBoundsMinAndBand.w;
    float voxelSize = max(header.localBoundsMaxAndVoxel.w, 1e-5f);

    float outsideDist = distanceToAabb(localPos, bMin, bMax);
    float3 clampedPos = clamp(localPos, bMin, bMax - 1e-4f);

    float3 voxelCoord = (clampedPos - bMin) / voxelSize;
    uint3 brickCount = header.brickCountAndIndirection.xyz;
    uint3 brickCoord = min(uint3(floor(voxelCoord / (float)GP_MESH_SDF_BRICK_DIM)), brickCount - 1u);

    uint cellIndex = header.brickCountAndIndirection.w +
                     (brickCoord.z * brickCount.y + brickCoord.y) * brickCount.x + brickCoord.x;
    uint atlasBrick = indirectionTable[cellIndex];

    float localDist = band;
    if (atlasBrick == GP_MESH_SDF_INVALID_BRICK)
    {
        localDist = band;
    }
    else if (atlasBrick == GP_MESH_SDF_SOLID_INSIDE_BRICK)
    {
        localDist = -band;
    }
    else
    {
        uint ax = atlasBrick % atlasEdgeBricks;
        uint ay = (atlasBrick / atlasEdgeBricks) % atlasEdgeBricks;
        uint az = atlasBrick / (atlasEdgeBricks * atlasEdgeBricks);

        float3 inBrickVoxel = clamp(voxelCoord - float3(brickCoord * GP_MESH_SDF_BRICK_DIM), 0.5f, 7.5f);
        float3 atlasTexel = float3(uint3(ax, ay, az) * GP_MESH_SDF_BRICK_DIM) + inBrickVoxel;
        float invAtlasTexelEdge = 1.0f / (float)(atlasEdgeBricks * GP_MESH_SDF_BRICK_DIM);
        float encodedSample = brickAtlas.SampleLevel(linearClampSampler, atlasTexel * invAtlasTexelEdge, 0.0f);
        localDist = (encodedSample * 2.0f - 1.0f) * band;
    }

    return (outsideDist > 0.0f) ? (outsideDist + max(localDist, 0.0f)) : localDist;
}

/// @brief Samples one level of the stacked Global SDF clipmap volume with exact 3-axis toroidal trilinear filtering.
/// @details Uses two Z-slice bilinear taps (`Wrap` in XY, explicit modulo-wrapped Z) so sampling never bleeds across
///          adjacent clipmap levels in the stacked `Texture3D`.
float sampleGlobalSdfLevel(
    Clipmap3DLevelParams level,
    uint levelIndex,
    uint levelCount,
    Texture3D<float> globalSdfVolume,
    SamplerState linearWrapSampler,
    float3 worldPos
)
{
    uint res = (uint)level.toroidalOrigin.w;
    float resF = (float)res;
    float totalDepthF = (float)(res * levelCount);

    float3 uvw = clipmapWorldToToroidalUvw(level, worldPos);
    float zTexel = uvw.z * resF - 0.5f;
    int zFloor = (int)floor(zTexel);
    float zFrac = frac(zTexel);

    int resI = (int)res;
    uint z0 = (uint)(((zFloor % resI) + resI) % resI);
    uint z1 = (z0 + 1u) % res;

    float w0 = ((float)(levelIndex * res + z0) + 0.5f) / totalDepthF;
    float w1 = ((float)(levelIndex * res + z1) + 0.5f) / totalDepthF;

    float d0 = globalSdfVolume.SampleLevel(linearWrapSampler, float3(uvw.xy, w0), 0.0f);
    float d1 = globalSdfVolume.SampleLevel(linearWrapSampler, float3(uvw.xy, w1), 0.0f);
    return lerp(d0, d1, zFrac);
}

/// @brief Samples the finest Global SDF clipmap level covering `worldPos`, returning `+maxDist` if outside all levels.
float sampleGlobalSdf(
    Clipmap3DLevelParams levels[GP_CLIPMAP_3D_MAX_LEVELS],
    uint levelCount,
    Texture3D<float> globalSdfVolume,
    SamplerState linearWrapSampler,
    float3 worldPos,
    out float outVoxelSize
)
{
    uint levelIdx = clipmapSelectLevel(levels, levelCount, worldPos, 1.0f);
    if (levelIdx >= levelCount)
    {
        outVoxelSize = levels[max(levelCount, 1u) - 1u].voxelSizeAndInvExtent.x;
        return levels[max(levelCount, 1u) - 1u].centerAndHalfExtent.w;
    }

    outVoxelSize = levels[levelIdx].voxelSizeAndInvExtent.x;
    return sampleGlobalSdfLevel(levels[levelIdx], levelIdx, levelCount, globalSdfVolume, linearWrapSampler, worldPos);
}

/// @brief Estimates the world-space surface normal at `worldPos` via central-difference gradient of the Global SDF.
float3 computeGlobalSdfNormal(
    Clipmap3DLevelParams levels[GP_CLIPMAP_3D_MAX_LEVELS],
    uint levelCount,
    Texture3D<float> globalSdfVolume,
    SamplerState linearWrapSampler,
    float3 worldPos
)
{
    float voxelSize = 0.25f;
    float unused = sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos, voxelSize);
    float eps = max(voxelSize * 0.75f, 1e-3f);

    float dummy = 0.0f;
    float dx = sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos + float3(eps, 0, 0), dummy) -
               sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos - float3(eps, 0, 0), dummy);
    float dy = sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos + float3(0, eps, 0), dummy) -
               sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos - float3(0, eps, 0), dummy);
    float dz = sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos + float3(0, 0, eps), dummy) -
               sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, worldPos - float3(0, 0, eps), dummy);

    float3 grad = float3(dx, dy, dz);
    float len = length(grad);
    return (len > 1e-6f) ? (grad / len) : float3(0.0f, 1.0f, 0.0f);
}

/// @brief Sphere-traces the Global SDF clipmaps along `(rayOrigin, rayDir)` in `[tMin, tMax]`.
GlobalSdfTraceResult sphereTraceGlobalSdf(
    Clipmap3DLevelParams levels[GP_CLIPMAP_3D_MAX_LEVELS],
    uint levelCount,
    Texture3D<float> globalSdfVolume,
    SamplerState linearWrapSampler,
    float3 rayOrigin,
    float3 rayDir,
    float tMin,
    float tMax,
    uint maxSteps
)
{
    GlobalSdfTraceResult result;
    result.hit = false;
    result.hitT = tMax;
    result.hitPos = rayOrigin + rayDir * tMax;
    result.hitNormal = float3(0.0f, 1.0f, 0.0f);
    result.steps = 0u;

    float t = tMin;
    for (uint step = 0u; step < maxSteps && t < tMax; ++step)
    {
        result.steps = step + 1u;
        float3 pos = rayOrigin + rayDir * t;

        float voxelSize = 0.25f;
        float dist = sampleGlobalSdf(levels, levelCount, globalSdfVolume, linearWrapSampler, pos, voxelSize);
        float hitThreshold = voxelSize * 0.15f;

        if (dist <= hitThreshold)
        {
            result.hit = true;
            result.hitT = t;
            result.hitPos = pos;
            result.hitNormal = computeGlobalSdfNormal(levels, levelCount, globalSdfVolume, linearWrapSampler, pos);
            return result;
        }

        t += max(dist * 0.9f, voxelSize * 0.25f);
    }

    return result;
}

#endif   // GP_GI_GLOBAL_SDF_COMMON_HLSLI
