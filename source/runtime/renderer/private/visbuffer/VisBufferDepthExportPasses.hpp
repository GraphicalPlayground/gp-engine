// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "deferred/DeferredRendererInternal.hpp"

namespace gp::renderer::deferred
{

/// @brief Records compute HW + SW Visibility Buffer depth export (`VisBufferDepthExport.hlsl:mainCS`) followed by a
///        hardware `copyBufferToTexture` into `sceneDepth` (`D32_Float`), retiring the fullscreen `VisBufferMerge`
///        pass.
/// @param[in,out] builder Active render graph builder.
/// @param[in] pipeline Compute pipeline for `VisBufferDepthExport.hlsl:mainCS`.
/// @param[in] viewData Current frame view and shader resources.
/// @param[in] swVisBuffer64 64-bit SW raster output `(depthBits << 32) | visId`.
/// @param[in] visibilityBuffer Unified `R32_UInt` Visibility Buffer updated in-place via UAV.
/// @param[in] sceneDepth Hardware `D32_Float` depth target read as SRV and overwritten with the unified depth.
/// @param[in] passName Render-graph pass name for profiling and inspection.
void addVisBufferDepthExportPass(
    gp::rdg::RDGBuilder& builder,
    PipelineHandle pipeline,
    const DeferredViewData& viewData,
    RDGBufferHandle swVisBuffer64,
    RDGTextureHandle visibilityBuffer,
    RDGTextureHandle sceneDepth,
    gp::StringView passName
) noexcept;

}   // namespace gp::renderer::deferred
