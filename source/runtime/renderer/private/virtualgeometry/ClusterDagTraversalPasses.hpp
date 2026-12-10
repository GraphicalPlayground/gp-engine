// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "virtualgeometry/ClusterDagDispatchSchedule.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer::deferred
{

/// @brief Which view a traversal's transient buffers belong to (selects their debug names).
enum class ClusterDagTraversalView : gp::UInt8
{
    Main,    ///< Camera view, shared by pass 1 and pass 2.
    Shadow   ///< One shadow cascade.
};

/// @brief Pipelines, shaders and sampler of `ClusterDagTraverse.hlsl`, shared by every traversal of a frame.
struct ClusterDagTraversalShaders
{
public:
    PipelineHandle seedPipeline{};                                   ///< `seedCS`.
    PipelineHandle traversePipeline{};                               ///< `traverseNodeCS`.
    ShaderAssetHandle seedShader{};                                  ///< `seedCS`.
    ShaderAssetHandle traverseShader{};                              ///< `traverseNodeCS`.
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };   ///< Hi-Z sampler.
};

/// @brief Creates the transient node queues of one traversal and stores them in `outCulling`.
/// @details Two ping-pong queues and the pass-1 occluded list hold `queueCapacity` 8-byte nodes each; the instance
///          args and the `kClusterDagTraverseDispatchCount` level args are one 16-byte record each.
/// @param[in,out] builder Graph the buffers are created in.
/// @param[in] view Selects the debug names.
/// @param[in] queueCapacity Nodes each queue holds; appends past it fall back to the root group.
/// @param[out] outCulling Receives `dagQueueA/B`, `dagInstanceArgs`, `dagLevelArgs`, `pass1OccludedNodes/Args` and
///             `maxDagQueueItems`.
void createClusterDagQueueBuffers(
    gp::rdg::RDGBuilder& builder, ClusterDagTraversalView view, gp::UInt32 queueCapacity, CullingData& outCulling
) noexcept;

/// @brief Adds `seedCS`: publishes the instance list args and resets the per-pass counters of `culling`.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] passName Static pass name.
/// @param[in] shaders Traversal shaders.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] shadedView View being rendered (the pass is skipped when null).
/// @param[in] culling Buffers of this traversal (read while the passes are added).
/// @param[in] params Traversal constants (`queueLimits.y` is the instance count).
void addClusterDagSeedPass(
    gp::rdg::RDGBuilder& builder,
    const char* passName,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* shadedView,
    const CullingData& culling,
    const ClusterDagTraverseParams& params
) noexcept;

/// @brief Adds one traversal: a level-args clear, then `kClusterDagTraverseDispatchCount` indirect `traverseNodeCS`
///        dispatches planned by `planClusterDagDispatch`.
/// @details Pass 1 and shadows start from `ClusterDagNodeList::Instances` (after `addClusterDagSeedPass`); pass 2
///          starts from `ClusterDagNodeList::OccludedNodes`. Slots a dispatch does not use are bound to a buffer that
///          dispatch neither reads nor writes, so RDG never sees one buffer as SRV and UAV in the same pass.
/// @param[in,out] builder Graph the passes are added to.
/// @param[in] shaders Traversal shaders.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] shadedView View being rendered (the passes are skipped when null).
/// @param[in] culling Buffers of this traversal (read while the passes are added).
/// @param[in] hzb Hi-Z texture tested by this traversal.
/// @param[in] params Traversal constants; `queueLimits.z` is overwritten per dispatch.
/// @param[in] source `Instances` or `OccludedNodes`.
void addClusterDagTraversalPasses(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* shadedView,
    const CullingData& culling,
    RDGTextureHandle hzb,
    const ClusterDagTraverseParams& params,
    ClusterDagNodeList source
) noexcept;

}   // namespace gp::renderer::deferred
