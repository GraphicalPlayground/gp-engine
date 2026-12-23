// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "deferred/DeferredRendererInternal.hpp"
#include "shadows/vsm/VsmPageMarking.hpp"
#include "transfer/RDGReadbackRing.hpp"

namespace gp::renderer
{

class VsmPhysicalPagePool;

namespace deferred
{

/// @brief Records the VSM GPU page marking passes (`VsmClearRequested` + `VsmMarkPages`) over `sceneDepth`.
/// @details Uploads the pool's active `VsmProjectionData` array to a transient structured buffer, clears per-frame
///          `Requested` flags in `VSM.PageTable`, runs `VsmMarkPages.hlsl` to mark visible pages using screen-space
///          derivative clipmap/mip selection, writes `VsmMarkedPages` (`R32_UInt`) for visualization, and enqueues
///          non-blocking `VsmMarkStats` readback.
/// @param[in,out] builder Active render graph builder.
/// @param[in] clearPipeline Compute pipeline for `VsmMarkPages.hlsl:clearRequestedCS`.
/// @param[in] markPipeline Compute pipeline for `VsmMarkPages.hlsl:mainCS`.
/// @param[in] viewData Current frame view contract.
/// @param[in] pool Active VSM physical page pool supplying projections and table capacity.
/// @param[in] sceneDepth Finalized scene depth (`D32_Float`, including exported VisBuffer depth).
/// @param[in] levelBias Clipmap levels added to every pixel's choice (`updateVsmLevelBias`).
/// @param[in,out] vsmFrame Blackboard VSM frame data updated with `markedPagesVis` and `markStats`.
/// @param[in,out] statsReadback Non-blocking readback ring for `VsmMarkFeedback`.
void addVsmPageMarkingPasses(
    gp::rdg::RDGBuilder& builder,
    PipelineHandle clearPipeline,
    PipelineHandle markPipeline,
    const DeferredViewData& viewData,
    const VsmPhysicalPagePool& pool,
    RDGTextureHandle sceneDepth,
    gp::UInt32 levelBias,
    VsmFrameData& vsmFrame,
    gp::rdg::RDGReadbackRing<VsmMarkFeedback>& statsReadback
) noexcept;

}   // namespace deferred

}   // namespace gp::renderer
