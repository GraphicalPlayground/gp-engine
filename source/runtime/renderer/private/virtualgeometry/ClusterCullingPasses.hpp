// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/CullingViewParams.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "virtualgeometry/ClusterCulling.hpp"

namespace gp::renderer::deferred
{

/// @brief Everything one flat `ClusterCull.hlsl` dispatch needs besides the frame's `CullingData`.
struct ClusterCullPassDesc
{
public:
    gp::rdg::RDGComputeShader shader{};                              ///< `ClusterCull.hlsl:mainCS`.
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };   ///< Hi-Z sampler.
    const ShadedView* shadedView{ nullptr };   ///< Frame view (its geometry pool sizes the meshlet views), or null.
    CullingViewParams view{};                  ///< Camera, viewport and Hi-Z of the pass.
    ClusterCullFlags flags{ ClusterCullFlags::None };   ///< Enabled cluster tests and raster routing.
    RDGTextureHandle hzb{};                             ///< Hi-Z tested by the pass.
    CullPass pass{ CullPass::Pass1 };                   ///< Pass 1 (`ClusterCull`) or Pass 2 (`ClusterCullPass2`).
};

/// @brief Returns the cluster flags of the main view: the settings' tests plus software-raster routing.
/// @param[in] viewData Frame view contract.
/// @param[in] hasUsableHzb True when the pass binds a Hi-Z it may test against.
/// @return The flags shared by the flat cull and the cluster DAG traversal of the main view.
[[nodiscard]] inline ClusterCullFlags
    getMainClusterCullFlags(const DeferredViewData& viewData, const bool hasUsableHzb) noexcept
{
    ClusterCullFlags flags = viewData.settings.getClusterCullFlags(hasUsableHzb);
    if (viewData.useSwRaster)
    {
        flags |= ClusterCullFlags::SplitSwRaster;
    }
    return flags;
}

/// @brief Creates the cluster culling outputs (shared by the flat cull and the cluster DAG) and stores them in
///        `outCulling`.
/// @param[in,out] builder Graph the buffers are created in.
/// @param[in] instanceCount Live GPU Scene draws; 0 shrinks every list to one entry.
/// @param[in] viewSlices Views the visible list and its draw args are sized for (1 + cascades for DAG shadows).
/// @param[out] outCulling Receives the visible-cluster list, its draw args and counts, the Pass-1-occluded list, the
///             stats, the software-raster lists, `maxVisibleClusters` and `clusterViewSlices`.
void createClusterCullingBuffers(
    gp::rdg::RDGBuilder& builder, gp::UInt32 instanceCount, gp::UInt32 viewSlices, CullingData& outCulling
) noexcept;

/// @brief Adds one flat `ClusterCull.hlsl` dispatch: expands visible instances into compacted visible clusters.
/// @details Pass 1 (async compute) expands the instances `InstanceCull` kept (one group each) against the previous
///          frame's Hi-Z; Pass 2 expands the instances `InstanceCullPass2` disoccluded and re-tests the Pass-1-occluded
///          clusters (row `y = 1`) against this frame's Pass-1 Hi-Z.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] culling Frame culling buffers.
/// @param[in] desc Shader, view and flags of the pass.
void addClusterCullPass(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const ClusterCullPassDesc& desc
) noexcept;

}   // namespace gp::renderer::deferred
