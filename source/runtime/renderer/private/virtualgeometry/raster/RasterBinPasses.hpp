// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "virtualgeometry/raster/RasterBins.hpp"   // IWYU pragma: keep

namespace gp::renderer::deferred
{

/// @brief Transient GPU buffers produced by `addRasterBinPasses()` for one cull pass (Pass 1 or Pass 2).
struct RasterBinOutputs
{
public:
    RDGBufferHandle hwFixedArgs{};       ///< `DrawIndirectArgs` for fixed-function opaque HW clusters.
    RDGBufferHandle hwMaskedArgs{};      ///< `DrawIndirectArgs` for programmable alpha-masked HW clusters.
    RDGBufferHandle hwCompiledArgs{};    ///< `DrawIndirectArgs` for compiled masked / WPO clusters (HW and SW).
    RDGBufferHandle hwBinCounts{};       ///< `uint[kHwRasterBinCountUintCount]`: one `{ count, 1, 1, 0 }` per bin.
    RDGBufferHandle swFixedIndices{};    ///< `VisibleCluster` slot indices for opaque SW clusters.
    RDGBufferHandle swMaskedIndices{};   ///< `VisibleCluster` slot indices for alpha-masked SW clusters.
    RDGBufferHandle swBinArgs{};   ///< `uint[kSwRasterBinArgsUintCount]`: one 4-uint `SwRasterArgs` record per bin.
};

/// @brief Inputs to `addRasterBinPasses()` for one cull pass.
struct RasterBinPassInputs
{
public:
    const DeferredViewData* viewData{ nullptr };
    const CullingData* culling{ nullptr };
    RDGBufferHandle inHwClusterArgs{};
    RDGBufferHandle inHwClusterCounts{};
    gp::UInt32 hwCountSlot{ 0u };
    RDGBufferHandle inSwClusterIndices{};
    gp::UInt32 swArgsRecordOffset{ 0u };
    bool binSwClusters{ false };
    PipelineHandle preparePipeline{};
    PipelineHandle binHwPipeline{};
    PipelineHandle binSwPipeline{};
    const char* passTag{ "Pass1" };
    /// @brief Ready compiled masked / WPO shaders routed to `RasterBinKind::Compiled`; `0` ends the list.
    UInt32 compiledShaders[kMaxCompiledRasterShaders]{};
};

/// @brief Records the GPU-driven raster binning passes (`prepareCS` -> `binHwCS` [+ `binSwCS`]) separating
/// fixed-function
///        opaque clusters from alpha-masked clusters for HW and SW rasterization.
/// @param[in,out] builder Active render graph builder.
/// @param[in] inputs Input cluster lists and pipelines for this pass.
/// @return Partitioned HW and SW indirect draw/dispatch buffers.
[[nodiscard]] RasterBinOutputs
    addRasterBinPasses(gp::rdg::RDGBuilder& builder, const RasterBinPassInputs& inputs) noexcept;

}   // namespace gp::renderer::deferred
