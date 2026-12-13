// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/CullingViewParams.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "transfer/RDGReadbackRing.hpp"
#include "virtualgeometry/ClusterCulling.hpp"   // IWYU pragma: keep
#include "virtualgeometry/ClusterDagTraversalPasses.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

namespace gp::renderer::deferred
{

/// @brief Everything one cluster DAG cull needs besides its `CullingData` buffers.
struct ClusterDagCullDesc
{
public:
    ClusterDagTraversalShaders shaders{};                  ///< Seed and traversal shaders.
    PassResources passResources{};                         ///< Shader and pipeline registries.
    const ShadedView* shadedView{ nullptr };               ///< View being rendered (passes skipped when null).
    rendercore::PackedView views[kClusterDagMaxViews]{};   ///< Views of the traversal; view 0 is the main camera.
    gp::UInt32 viewCount{ 0u };                            ///< Live entries of `views`.
    RDGTextureHandle hzb{};                                ///< Hi-Z sampled by views whose `hzbIndex` is 0.
};

/// @brief Adds one cluster DAG cull: the view upload and traversal constants, then the seed and traversal passes.
/// @details The one entry every cluster DAG cull goes through (main Pass 1 and Pass 2, the cascades riding along as
///          extra views of the same traversal):
///          - Pass 1: `seedCS` publishes one root per instance and view, then the traversal walks all of them.
///          - Pass 2: the traversal starts from the nodes Pass 1 found occluded; there is no seed.
/// @param[in,out] builder Graph the passes are added to.
/// @param[in] culling Frame culling buffers, shared by every view.
/// @param[in] desc Shaders and views of the cull.
/// @param[in] pass Pass 1 or Pass 2.
void addClusterDagCullPasses(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const ClusterDagCullDesc& desc, CullPass pass
) noexcept;

/// @brief Builds the cull description of the frame's cluster DAG traversal.
/// @details View 0 is the main camera: the settings' tests, software-raster routing, and page streaming when the
///          feedback ring is live. With `culling.useClusterDagShadows`, views `1 + c` are the shadow cascades: LOD from
///          the main camera with a relaxed error on farther cascades, frustum-culled against the cascade, no Hi-Z.
/// @param[in] viewData Frame view contract (settings, cascades, shadow map size).
/// @param[in] culling Frame culling buffers (`usePageStreaming`, `useClusterDagShadows`).
/// @param[in] shaders Seed and traversal shaders.
/// @param[in] view Camera, viewport and Hi-Z of the main view in this pass.
/// @param[in] hzb Hi-Z tested by the main view.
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
