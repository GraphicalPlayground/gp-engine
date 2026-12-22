// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_RASTER_BIN_COMMON_HLSLI
#define GP_RASTER_BIN_COMMON_HLSLI

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

static const uint kRasterBinFixedFunction = 0u;
static const uint kRasterBinMasked = 1u;
static const uint kRasterBinCompiled = 2u;   // Compiled masked / WPO material (P8.1); HW raster only.
static const uint kRasterBinCount = 3u;
static const uint kMaxCompiledRasterShaders = 8u;
static const uint kRasterBinBuildGroupSize = 64u;
static const uint kHwRasterBinCountStride = 4u;   // { count, 1, 1, 0 } per bin (drawIndirectCount + drawMeshTasksIndirect).

/// Classifies a visible cluster into `kRasterBinFixedFunction` (opaque) or `kRasterBinMasked` (alpha-tested).
/// Mirrors `gp::renderer::classifyClusterRasterBin` in `RasterBins.hpp`.
/// `compiledShaders` lists the ready compiled masked / WPO `MaterialShaderId`s (`0` ends it); their clusters go to
/// `kRasterBinCompiled` first.
uint classifyClusterRasterBin(
    VisibleCluster vc, StructuredBuffer<GpuMaterial> materialTable, uint4 compiledShaders[kMaxCompiledRasterShaders / 4u]
)
{
    const GpuMaterial mat = materialTable[vc.materialIndex];
    const uint shaderId = mat.reserved.y;
    [unroll] for (uint i = 0u; i < kMaxCompiledRasterShaders; ++i)
    {
        if (shaderId != 0u && compiledShaders[i / 4u][i % 4u] == shaderId)
        {
            return kRasterBinCompiled;
        }
    }
    if ((vc.flags & GP_MESHLET_FLAG_ALPHA_MASKED) != 0u)
    {
        return kRasterBinMasked;
    }
    if ((mat.textures2AndFlags.y & GP_MATERIAL_FLAG_ALPHA_MASKED) != 0u || mat.materialParams.z > 0.0f)
    {
        return kRasterBinMasked;
    }
    return kRasterBinFixedFunction;
}

/// Debug views' classification: fixed-function or masked only (the `Compiled` bin is a per-frame CPU choice).
uint classifyClusterRasterBin(VisibleCluster vc, StructuredBuffer<GpuMaterial> materialTable)
{
    uint4 noCompiledShaders[kMaxCompiledRasterShaders / 4u] = { uint4(0u, 0u, 0u, 0u), uint4(0u, 0u, 0u, 0u) };
    return classifyClusterRasterBin(vc, materialTable, noCompiledShaders);
}

#endif   // GP_RASTER_BIN_COMMON_HLSLI
