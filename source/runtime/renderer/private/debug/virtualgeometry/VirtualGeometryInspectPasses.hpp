// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "debug/virtualgeometry/VirtualGeometryInspect.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "transfer/RDGReadbackRing.hpp"

namespace gp::renderer::deferred
{

/// @brief Records the GPU Virtual Geometry inspection pass (`VirtualGeometryInspect.hlsl:mainCS`): clears the 128-byte
///        output buffer, resolves the picked pixel `(pickX, pickY)` + full-frame hierarchy/LOD histogram, and enqueues
///        a non-blocking readback into `readbackRing`.
/// @param[in,out] builder Active render graph builder.
/// @param[in] pipeline Compute pipeline for `VirtualGeometryInspect.hlsl:mainCS`.
/// @param[in] viewData Current frame view and shader resources.
/// @param[in] culling Culling blackboard data (`visibleClusters`, `clusterPageFixups`, `pageResidencyTable`,
/// `materialTable`).
/// @param[in] visibilityBuffer Final unified `R32_UInt` Visibility Buffer.
/// @param[in] pickX Picked X pixel coordinate (clamped to `[0, width - 1]`).
/// @param[in] pickY Picked Y pixel coordinate (clamped to `[0, height - 1]`).
/// @param[in,out] readbackRing Non-blocking ring buffer receiving `VirtualGeometryInspectData`.
void addVirtualGeometryInspectPass(
    gp::rdg::RDGBuilder& builder,
    PipelineHandle pipeline,
    const DeferredViewData& viewData,
    const CullingData& culling,
    RDGTextureHandle visibilityBuffer,
    gp::UInt32 pickX,
    gp::UInt32 pickY,
    gp::rdg::RDGReadbackRing<VirtualGeometryInspectData>& readbackRing
) noexcept;

}   // namespace gp::renderer::deferred
