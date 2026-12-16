// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "virtualgeometry/ClusterDagDispatchSchedule.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

namespace gp::renderer::deferred
{

/// @brief Pipelines, shaders and sampler of `ClusterDagTraverse.hlsl`, shared by every traversal of a frame.
struct ClusterDagTraversalShaders
{
public:
    PipelineHandle seedPipeline{};                                   ///< `seedCS`.
    PipelineHandle seedCullPipeline{};                               ///< `ClusterDagSeedCull.hlsl:mainCS`.
    PipelineHandle traversePipeline{};                               ///< `traverseNodeCS`.
    PipelineHandle retestClustersPipeline{};                         ///< `retestOccludedClustersCS`.
    ShaderAssetHandle seedShader{};                                  ///< `seedCS`.
    ShaderAssetHandle seedCullShader{};                              ///< `ClusterDagSeedCull.hlsl:mainCS`.
    ShaderAssetHandle traverseShader{};                              ///< `traverseNodeCS`.
    ShaderAssetHandle retestClustersShader{};                        ///< `retestOccludedClustersCS`.
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };   ///< Hi-Z sampler.
};

/// @brief The views one traversal tests against: the uploaded `PackedView` list and the Hi-Z its views may sample.
struct ClusterDagViewSet
{
public:
    RDGBufferHandle buffer{};   ///< `StructuredBuffer<PackedView>` from `addClusterDagViewsUploadPass`.
    gp::UInt32 count{ 0u };     ///< Views in `buffer`.
    RDGTextureHandle hzb{};     ///< Hi-Z 0, sampled by views whose `hzbIndex` is 0.
};

/// @brief Creates the transient node queues of the frame's traversal and stores them in `outCulling`.
/// @details Two ping-pong queues and the pass-1 occluded list hold `queueCapacity` 12-byte nodes each; the instance
///          args and the `kClusterDagTraverseDispatchCount` level args are one 16-byte record each. Every view of the
///          traversal shares them.
/// @param[in,out] builder Graph the buffers are created in.
/// @param[in] queueCapacity Nodes each queue holds; appends past it fall back to the root group.
/// @param[out] outCulling Receives `dagQueueA/B`, `dagInstanceArgs`, `dagLevelArgs`, `pass1OccludedNodes/Args`,
///             `pass1OccludedDagClusters/Args`, and `maxDagQueueItems`.
void createClusterDagQueueBuffers(
    gp::rdg::RDGBuilder& builder, gp::UInt32 queueCapacity, CullingData& outCulling
) noexcept;

/// @brief Creates a `PackedView` buffer and adds the copy pass that fills it with `views`.
/// @note The views are copied into the pass data while the pass is added, so `views` may be a stack array.
/// @param[in,out] builder Graph the buffer and the pass are added to.
/// @param[in] views First of `viewCount` views.
/// @param[in] viewCount Views to upload, clamped to `kClusterDagMaxViews`.
/// @return The view buffer (one entry at least, so it always binds).
[[nodiscard]] RDGBufferHandle addClusterDagViewsUploadPass(
    gp::rdg::RDGBuilder& builder, const rendercore::PackedView* views, gp::UInt32 viewCount
) noexcept;

/// @brief Adds `seedCS`: publishes the instance list args and resets the per-pass counters of `culling`.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] passName Static pass name.
/// @param[in] shaders Traversal shaders.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] shadedView View being rendered (the pass is skipped when null).
/// @param[in] culling Buffers of this traversal (read while the passes are added).
/// @param[in] params Traversal constants (`queueLimits.y * queueLimits.w` roots are seeded).
void addClusterDagSeedPass(
    gp::rdg::RDGBuilder& builder,
    const char* passName,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* shadedView,
    const CullingData& culling,
    const ClusterDagTraverseParams& params
) noexcept;

/// @brief Adds `ClusterDagSeedCull.hlsl`: appends the DAG instances with a draw slot set in `culling.dagSeedMask`
///        to `culling.dagInstances` and reserves their roots in `culling.dagInstanceArgs`.
/// @details Runs after a seed whose `queueLimits.y` is 0, so the args count only the survivors; the traversal then
///          walks the compacted list. The source list is `culling.dagSourceInstances`.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] shaders Traversal shaders.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] shadedView View being rendered (the pass is skipped when null).
/// @param[in] culling Buffers of this traversal (read while the pass is added).
/// @param[in] viewCount Views of the traversal: each survivor reserves one root per view.
void addClusterDagSeedCullPass(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* shadedView,
    const CullingData& culling,
    gp::UInt32 viewCount
) noexcept;

/// @brief Adds one traversal: a level-args clear, then `kClusterDagTraverseDispatchCount` indirect `traverseNodeCS`
///        dispatches planned by `planClusterDagDispatch`.
/// @details Pass 1 starts from `ClusterDagNodeList::Instances` (after `addClusterDagSeedPass`), once per instance and
///          view; pass 2 starts from `ClusterDagNodeList::OccludedNodes`. Slots a dispatch does not use are bound to a
///          buffer that dispatch neither reads nor writes, so RDG never sees one buffer as SRV and UAV in the same
///          pass.
/// @param[in,out] builder Graph the passes are added to.
/// @param[in] shaders Traversal shaders.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] shadedView View being rendered (the passes are skipped when null).
/// @param[in] culling Buffers of this traversal (read while the passes are added).
/// @param[in] views Views and Hi-Z tested by this traversal.
/// @param[in] params Traversal constants; `queueLimits.z` is overwritten per dispatch.
/// @param[in] source `Instances` or `OccludedNodes`.
void addClusterDagTraversalPasses(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* shadedView,
    const CullingData& culling,
    const ClusterDagViewSet& views,
    const ClusterDagTraverseParams& params,
    ClusterDagNodeList source
) noexcept;

/// @brief Adds the Pass-2 indirect compute dispatch (`retestOccludedClustersCS`) that re-tests Pass-1 Hi-Z-occluded
///        clusters against this frame's Pass-1 Hi-Z (`HZBPass1`) and emits disoccluded survivors.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] shaders Traversal shaders (`retestClustersShader` / `retestClustersPipeline`).
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] shadedView View being rendered (the pass is skipped when null).
/// @param[in] culling Buffers of this traversal (`pass1OccludedDagClusters/Args` and output lists).
/// @param[in] views Views and Pass-1 Hi-Z tested by this pass.
/// @param[in] params Traversal constants (`outputLimits[2] == 1`, `outputLimits[3]` = occluded capacity).
void addClusterDagRetestClustersPass(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* shadedView,
    const CullingData& culling,
    const ClusterDagViewSet& views,
    const ClusterDagTraverseParams& params
) noexcept;

}   // namespace gp::renderer::deferred
