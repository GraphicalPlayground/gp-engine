// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "resources/GeometryPool.hpp"

namespace gp::renderer::deferred
{

/// @brief How much of the GPU Scene changed since the last upload.
struct SceneUploadCounts
{
public:
    gp::UInt32 recordCount{ 0u };        ///< Dirty instance records to scatter.
    gp::UInt32 payloadSize{ 0u };        ///< `float4` payload elements the dirty records carry.
    gp::UInt32 materialCount{ 0u };      ///< Material table entries to rewrite (0: table unchanged).
    gp::UInt32 dagInstanceCount{ 0u };   ///< Cluster DAG instance records to rewrite (0: list unchanged).
};

/// @brief Staging buffers `SceneUpload` writes and `SceneScatterUpload` reads.
struct GpuSceneUploadBuffers
{
public:
    RDGBufferHandle records{};          ///< `GpuSceneUploadRecord` per dirty draw.
    RDGBufferHandle payload{};          ///< Payload slices of the dirty draws (`float4`).
    gp::UInt32 payloadCapacity{ 0u };   ///< `float4` capacity of `payload`.
};

/// @brief Imports the persistent GPU Scene buffers into the graph and stores them in `outCulling`.
/// @details A buffer the GPU Scene just (re)created imports as `Discard`; otherwise it imports in its rest state, the
///          state of its last reader (culling for `Bounds`, the scene vertex stages for the others). After a capacity
///          growth, adds one copy pass per buffer moving the live slots from the pre-growth buffers
///          (`GpuScene::getPendingGrowCopySlotCount()`), so only changed slots go through `SceneUpload`. The instance
///          payload buffer never grow-copies: a payload growth re-uploads every live slice.
/// @param[in,out] builder Graph the buffers are imported into.
/// @param[in,out] gpuScene Scene whose "is new" flags are consumed.
/// @param[out] outCulling Receives `gpuScene[]`, `instancePayload`, `materialTable` and `dagInstances`.
/// @return The upload staging buffers, read by `SceneScatterUpload`.
[[nodiscard]] GpuSceneUploadBuffers
    importGpuScene(gp::rdg::RDGBuilder& builder, GpuScene& gpuScene, CullingData& outCulling) noexcept;

/// @brief Adds `SceneUpload`: the copy pass that writes this frame's dirty GPU Scene data and zeroes every per-frame
///        culling counter.
/// @details One copy pass opens the frame's culling work: dirty instance records into `upload`, the material table and
///          DAG instance list when dirty, then the indirect, occluded, Hi-Z, cluster and software-raster counters.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] gpuScene Scene whose dirty data the pass writes (kept by pointer until execution).
/// @param[in] upload Upload staging buffers from `importGpuScene`.
/// @param[in] culling Frame culling buffers (every counter must exist).
/// @param[in] counts Dirty data to write.
void addSceneUploadPass(
    gp::rdg::RDGBuilder& builder,
    GpuScene& gpuScene,
    const GpuSceneUploadBuffers& upload,
    const CullingData& culling,
    const SceneUploadCounts& counts
) noexcept;

/// @brief Adds `SceneScatterUpload`: copies each upload record into its slot of every GPU Scene buffer and its
///        payload slice into the instance payload buffer.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] shader `SceneScatterUpload.hlsl`.
/// @param[in] upload Upload staging buffers written by `SceneUpload`.
/// @param[in] recordCount Records to scatter (0 records no work).
/// @param[in] culling Frame culling buffers (the GPU Scene targets).
void addSceneScatterUploadPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGComputeShader& shader,
    const GpuSceneUploadBuffers& upload,
    gp::UInt32 recordCount,
    const CullingData& culling
) noexcept;

/// @brief Imports the `GeometryPool` arenas the culling and raster passes read, and stores them in `outCulling`.
/// @details Written only by uploads outside the graph, which leave every arena in the pool's rest state (vertex-stage
///          SRV), so they import and leave in that state. A group of arenas missing any member is not imported.
/// @param[in,out] builder Graph the buffers are imported into.
/// @param[in] pool Geometry pool of the frame.
/// @param[out] outCulling Receives the vertex streams, meshlet arenas and cluster DAG arenas with their capacities.
/// @brief Returns the per-frame byte budget of the GPU Scene payload defrag (`r.GpuScene.PayloadDefragBudgetKB`).
/// @return Bytes `GpuScene::compactPayload()` may move this frame (0: defrag off).
[[nodiscard]] gp::UInt32 getPayloadDefragBudget() noexcept;

void importGeometryPool(gp::rdg::RDGBuilder& builder, const GeometryPool& pool, CullingData& outCulling) noexcept;

}   // namespace gp::renderer::deferred
