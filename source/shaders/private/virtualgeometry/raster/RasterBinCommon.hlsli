// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_RASTER_BIN_COMMON_HLSLI
#define GP_RASTER_BIN_COMMON_HLSLI

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

static const uint kRasterBinFixedFunction = 0u;
static const uint kRasterBinMasked = 1u;
static const uint kRasterBinCount = 2u;
static const uint kRasterBinBuildGroupSize = 64u;
static const uint kHwRasterBinCountStride = 4u;   // { count, 1, 1, 0 } per bin (drawIndirectCount + drawMeshTasksIndirect).

/// Classifies a visible cluster into `kRasterBinFixedFunction` (opaque) or `kRasterBinMasked` (alpha-tested).
/// Mirrors `gp::renderer::classifyClusterRasterBin` in `RasterBins.hpp`.
uint classifyClusterRasterBin(VisibleCluster vc, StructuredBuffer<GpuMaterial> materialTable)
{
    if ((vc.flags & GP_MESHLET_FLAG_ALPHA_MASKED) != 0u)
    {
        return kRasterBinMasked;
    }
    const GpuMaterial mat = materialTable[vc.materialIndex];
    if ((mat.textures2AndFlags.y & GP_MATERIAL_FLAG_ALPHA_MASKED) != 0u || mat.materialParams.z > 0.0f)
    {
        return kRasterBinMasked;
    }
    return kRasterBinFixedFunction;
}

#endif   // GP_RASTER_BIN_COMMON_HLSLI
