// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/CullingViewParams.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "transfer/RDGReadbackRing.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include "virtualgeometry/ClusterDagTraversalPasses.hpp"

namespace gp::renderer::deferred
{

/// @brief Everything one cluster DAG cull needs besides its `CullingData` buffers.
struct ClusterDagCullDesc
{
public:
    ClusterDagTraversalShaders shaders{};               ///< Seed and traversal shaders.
    PassResources passResources{};                      ///< Shader and pipeline registries.
    const ShadedView* shadedView{ nullptr };            ///< View being rendered (passes skipped when null).
    CullingViewParams view{};                           ///< Camera, viewport and Hi-Z of the cull.
    ClusterCullFlags flags{ ClusterCullFlags::None };   ///< Enabled cluster tests and raster routing.
    gp::Float32 maxPixelsPerEdge{ 1.0f };               ///< LOD error threshold in pixels.
    RDGTextureHandle hzb{};                             ///< Hi-Z tested by the traversal.
    ClusterDagTraversalView traversalView{ ClusterDagTraversalView::Main };   ///< Main camera or a shadow cascade.
};

/// @brief Adds one cluster DAG cull: the traversal constants, then the seed and traversal passes of `pass`.
/// @details The one entry every cluster DAG cull goes through (main Pass 1, main Pass 2, each shadow cascade):
///          - Pass 1: `seedCS` publishes the instance list, then the traversal starts from every instance root.
///          - Pass 2: the traversal starts from the nodes Pass 1 found occluded; there is no seed.
/// @param[in,out] builder Graph the passes are added to.
/// @param[in] culling Buffers of this traversal (main view's, or a cascade's own copy).
/// @param[in] desc Shaders, view and flags of the cull.
/// @param[in] pass Pass 1 or Pass 2.
void addClusterDagCullPasses(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const ClusterDagCullDesc& desc, CullPass pass
) noexcept;

/// @brief Builds the cull description of the main view's cluster DAG traversal.
/// @details Flags are the settings' tests, software-raster routing, and page streaming when the feedback ring is live.
/// @param[in] viewData Frame view contract.
/// @param[in] culling Frame culling buffers (`usePageStreaming`).
/// @param[in] shaders Seed and traversal shaders.
/// @param[in] view Camera, viewport and Hi-Z of the pass.
/// @param[in] hzb Hi-Z tested by the pass.
/// @param[in] hasUsableHzb True when `hzb` may be tested.
/// @return The description.
[[nodiscard]] ClusterDagCullDesc makeMainClusterDagCullDesc(
    const DeferredViewData& viewData,
    const CullingData& culling,
    const ClusterDagTraversalShaders& shaders,
    const CullingViewParams& view,
    RDGTextureHandle hzb,
    bool hasUsableHzb
) noexcept;

/// @brief Copies this frame's traversal counters and HW / SW cluster counts into the next readback slot.
/// @details Initializes `readback` on first use. Read back `RDGReadbackBufferRing` latency frames later by
///          `readClusterDagStats`.
/// @param[in,out] builder Graph the copies are added to.
/// @param[in,out] readback Readback ring of the stats.
/// @param[in] culling Frame culling buffers (`clusterStats`, `clusterIndirectCounts`, `swIndirectArgs`).
void addClusterDagStatsReadback(
    gp::rdg::RDGBuilder& builder, gp::rdg::RDGReadbackBufferRing& readback, const CullingData& culling
) noexcept;

/// @brief Reads the oldest retired stats slot into `outStats`, if one is ready.
/// @details The slot was written by a frame that has retired, so the read never waits on the GPU.
/// @param[in,out] readback Readback ring of the stats.
/// @param[in] frameIndex Current frame index.
/// @param[out] outStats Receives the counters and `isActive = true` when a slot was read; untouched otherwise.
void readClusterDagStats(
    gp::rdg::RDGReadbackBufferRing& readback, gp::UInt64 frameIndex, ClusterDagLiveStats& outStats
) noexcept;

}   // namespace gp::renderer::deferred
