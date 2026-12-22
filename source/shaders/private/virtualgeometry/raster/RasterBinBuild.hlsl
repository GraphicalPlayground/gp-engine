// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Raster Binning pass (P3.7): separates fixed-function opaque clusters from programmable (alpha-masked) clusters
// for both hardware (`DrawIndirectArgs`) and software (`SwClusterIndices` + wrapped `SwRasterArgs`) rasterizers.
//
// Entry points:
//   - `prepareCS` : Resets per-bin HW/SW counters and writes GPU-driven indirect dispatch args `{ ceil(N/64), 1, 1 }`
//                   for `binHwCS` and `binSwCS` (zero CPU readback).
//   - `binHwCS`   : Partitions HW `DrawIndirectArgs` into `[0, maxClusters)` (fixed-function) and
//                   `[maxClusters, 2*maxClusters)` (masked) with per-bin `drawIndirectCount` counts.
//   - `binSwCS`   : Partitions SW cluster slot indices into `[0, maxClusters)` (fixed-function) and
//                   `[maxClusters, 2*maxClusters)` (masked) with per-bin wrapped `SwRasterArgs` records.

#include "/Engine/RenderCore/culling/DrawIndirectArgs.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterArgs.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/raster/RasterBinCommon.hlsli"

uint4 uParams;   // x: maxClustersPerBin, y: hwCountSlot, z: swArgsRecordOffset, w: unused.
uint4 uCompiledShaders[kMaxCompiledRasterShaders / 4u];   // Ready compiled masked / WPO `MaterialShaderId`s; 0 ends.

#if defined(GP_RASTER_BIN_ENTRY_PREPARE)

[[vk::binding(1)]] StructuredBuffer<uint> gInHwClusterCounts;
[[vk::binding(2)]] StructuredBuffer<uint> gInSwIndirectArgs;
[[vk::binding(3)]] RWStructuredBuffer<uint> gOutHwBinCounts;
[[vk::binding(4)]] RWStructuredBuffer<uint> gOutSwBinArgs;
[[vk::binding(5)]] RWStructuredBuffer<uint> gOutBinDispatchArgs;   // [0..2]: binHwCS args, [3..5]: binSwCS args.

[numthreads(1, 1, 1)]
void prepareCS()
{
    const uint maxClusters = uParams.x;
    const uint hwCount = min(gInHwClusterCounts[uParams.y], maxClusters);
    const uint swCount = min(gInSwIndirectArgs[uParams.z + kSwRasterArgsClusterCount], maxClusters);

    [unroll]
    for (uint bin = 0u; bin < kRasterBinCount; ++bin)
    {
        const uint hwBase = bin * kHwRasterBinCountStride;
        gOutHwBinCounts[hwBase + 0u] = 0u;
        gOutHwBinCounts[hwBase + 1u] = 1u;
        gOutHwBinCounts[hwBase + 2u] = 1u;
        gOutHwBinCounts[hwBase + 3u] = 0u;
        resetSwRasterArgs(gOutSwBinArgs, bin * kSwRasterArgsUintsPerPass);
    }

    gOutBinDispatchArgs[0u] = (hwCount + kRasterBinBuildGroupSize - 1u) / kRasterBinBuildGroupSize;
    gOutBinDispatchArgs[1u] = 1u;
    gOutBinDispatchArgs[2u] = 1u;

    gOutBinDispatchArgs[3u] = (swCount + kRasterBinBuildGroupSize - 1u) / kRasterBinBuildGroupSize;
    gOutBinDispatchArgs[4u] = 1u;
    gOutBinDispatchArgs[5u] = 1u;
}

#elif defined(GP_RASTER_BIN_ENTRY_SW)

[[vk::binding(1)]] StructuredBuffer<uint> gInSwClusterIndices;
[[vk::binding(2)]] StructuredBuffer<uint> gInSwIndirectArgs;
[[vk::binding(3)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(4)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(5)]] RWStructuredBuffer<uint> gOutSwFixedIndices;
[[vk::binding(6)]] RWStructuredBuffer<uint> gOutSwMaskedIndices;
[[vk::binding(7)]] RWStructuredBuffer<uint> gOutSwBinArgs;
[[vk::binding(8)]] RWStructuredBuffer<DrawIndirectArgs> gOutHwCompiledArgs;
[[vk::binding(9)]] RWStructuredBuffer<uint> gOutHwBinCounts;

[numthreads(kRasterBinBuildGroupSize, 1, 1)]
void binSwCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint maxClusters = uParams.x;
    const uint swCount = min(gInSwIndirectArgs[uParams.z + kSwRasterArgsClusterCount], maxClusters);
    if (dtid.x >= swCount)
    {
        return;
    }

    const uint clusterSlot = gInSwClusterIndices[dtid.x];
    const VisibleCluster vc = gVisibleClusters[clusterSlot];
    const uint bin = classifyClusterRasterBin(vc, gMaterialTable, uCompiledShaders);
    if (bin == kRasterBinCompiled)
    {
        // The SW rasterizer has no compiled material: draw the cluster in HW. The compiled vertex shader culls the
        // triangles past the meshlet's own count.
        uint hwSlot = 0u;
        InterlockedAdd(gOutHwBinCounts[kRasterBinCompiled * kHwRasterBinCountStride], 1u, hwSlot);
        if (hwSlot < maxClusters)
        {
            DrawIndirectArgs args;
            args.vertexCountPerInstance = GP_MAX_MESHLET_TRIANGLES * 3u;
            args.instanceCount = 1u;
            args.startVertexLocation = 0u;
            args.startInstanceLocation = clusterSlot;
            gOutHwCompiledArgs[hwSlot] = args;
        }
        return;
    }
    const uint outSlot = appendSwRasterCluster(gOutSwBinArgs, bin * kSwRasterArgsUintsPerPass, maxClusters);
    if (outSlot < maxClusters)
    {
        if (bin == kRasterBinMasked)
        {
            gOutSwMaskedIndices[outSlot] = clusterSlot;
        }
        else
        {
            gOutSwFixedIndices[outSlot] = clusterSlot;
        }
    }
}

#else

[[vk::binding(1)]] StructuredBuffer<DrawIndirectArgs> gInHwClusterArgs;
[[vk::binding(2)]] StructuredBuffer<uint> gInHwClusterCounts;
[[vk::binding(3)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(4)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(5)]] RWStructuredBuffer<DrawIndirectArgs> gOutHwFixedArgs;
[[vk::binding(6)]] RWStructuredBuffer<DrawIndirectArgs> gOutHwMaskedArgs;
[[vk::binding(7)]] RWStructuredBuffer<uint> gOutHwBinCounts;
[[vk::binding(8)]] RWStructuredBuffer<DrawIndirectArgs> gOutHwCompiledArgs;

[numthreads(kRasterBinBuildGroupSize, 1, 1)]
void binHwCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint maxClusters = uParams.x;
    const uint hwCount = min(gInHwClusterCounts[uParams.y], maxClusters);
    if (dtid.x >= hwCount)
    {
        return;
    }

    const DrawIndirectArgs args = gInHwClusterArgs[dtid.x];
    const VisibleCluster vc = gVisibleClusters[args.startInstanceLocation];
    const uint bin = classifyClusterRasterBin(vc, gMaterialTable, uCompiledShaders);
    uint outSlot = 0u;
    InterlockedAdd(gOutHwBinCounts[bin * kHwRasterBinCountStride], 1u, outSlot);
    if (outSlot < maxClusters)
    {
        if (bin == kRasterBinCompiled)
        {
            gOutHwCompiledArgs[outSlot] = args;
        }
        else if (bin == kRasterBinMasked)
        {
            gOutHwMaskedArgs[outSlot] = args;
        }
        else
        {
            gOutHwFixedArgs[outSlot] = args;
        }
    }
}

#endif
