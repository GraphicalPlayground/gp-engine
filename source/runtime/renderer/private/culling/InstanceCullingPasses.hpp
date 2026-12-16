// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "culling/CullingViewParams.hpp"
#include "culling/spatialhash/SpatialHashTypes.hpp"
#include "culling/SpatialHashLayouts.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"

namespace gp::renderer::deferred
{

/// @brief Everything one `InstanceCull.hlsl` dispatch needs besides the frame's `CullingData`.
struct InstanceCullPassDesc
{
public:
    gp::rdg::RDGComputeShader shader{};                              ///< `InstanceCull.hlsl:mainCS`.
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };   ///< Hi-Z sampler.
    CullingViewParams view{};                                        ///< Camera and Hi-Z of the pass.
    RDGTextureHandle hzb{};                                          ///< Hi-Z tested by the pass.
    const math::Matrix4x4F* cascadeViewProj{ nullptr };   ///< Pass 1: the cascades culled alongside; else null.
    bool hasView{ false };                                ///< False: the pass culls nothing (no shaded view).
    bool enableFrustum{ false };                          ///< Frustum test switch.
    bool enableHzb{ false };                              ///< Hi-Z occlusion test switch.
    bool useSpatialHashCandidates{ false };               ///< Pass 1: read surviving draw slots from spatial hash.
    const SpatialHashFrameData* spatialHash{ nullptr };   ///< Optional spatial-hash candidate buffers for Pass 1.
    CullPass pass{ CullPass::Pass1 };                     ///< Pass 1 (`InstanceCull`) or Pass 2 (`InstanceCullPass2`).
};

/// @brief Creates the instance culling outputs and stores them in `outCulling`.
/// @details Indirect args hold one `indirectViewStride` slice per culled view (main + shadow cascades); the stride is
///          `max(1, instanceCount)`, so every buffer exists even on an empty scene.
/// @param[in,out] builder Graph the buffers are created in.
/// @param[in] instanceCount Live GPU Scene draws this frame.
/// @param[out] outCulling Receives `indirectDrawArgs`, `indirectDrawCounts`, `disoccludedIndirectArgs`,
///             `pass1OccludedIndices`, `pass1OccludedCount`, `instanceCount` and `indirectViewStride`.
void createInstanceCullingBuffers(
    gp::rdg::RDGBuilder& builder, gp::UInt32 instanceCount, CullingData& outCulling
) noexcept;

/// @brief Adds one `InstanceCull.hlsl` dispatch: frustum + Hi-Z tests compacting visible instances into indirect args.
/// @details Pass 1 (async compute) culls every instance for the main view and the shadow cascades, and records the
///          Hi-Z-occluded ones; Pass 2 re-tests only those against this frame's Pass-1 Hi-Z.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] culling Frame culling buffers.
/// @param[in] desc Shader, view and switches of the pass.
void addInstanceCullPass(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const InstanceCullPassDesc& desc
) noexcept;

/// @brief Adds the `SpatialHashCull.hlsl` compute pass that culls active `8^3` blocks against batched culling volumes
///        and emits surviving candidate draw slots into `spatialHash.candidateInstances`.
/// @param[in,out] builder Graph the passes are added to.
/// @param[in] spatialHash Blackboard contract published by `SceneCullingExtension::preRender()`.
/// @param[in] shader Compiled `SpatialHashCull.hlsl:mainCS` compute shader + pipeline.
/// @param[in] volumes Batched culling volumes (main view + shadow cascades / VSM view groups).
void addSpatialHashCullPass(
    gp::rdg::RDGBuilder& builder,
    const SpatialHashFrameData& spatialHash,
    const gp::rdg::RDGComputeShader& shader,
    gp::ConstVectorView<rendercore::SpatialHashCullingVolumeGpu> volumes
) noexcept;

}   // namespace gp::renderer::deferred
