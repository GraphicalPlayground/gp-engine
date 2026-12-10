// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "deferred/DeferredRenderer.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "deferred/SceneTextures.hpp"       // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"
#include "resources/BufferCreateDesc.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterDagDispatchSchedule.hpp"

/// @file DeferredRendererInternal.hpp
/// @brief Types shared by the deferred renderer's stage translation units (`DeferredRenderer.cpp`, `passes/*.cpp`).
/// @details Each stage is one `RDGPassRegistry` callback registered by `DeferredRenderer::registerPasses()`, in this
///          order. Stages exchange per-frame data only through POD blackboard contracts; `DeferredRenderer` itself only
///          carries what outlives a frame (pipelines, samplers, extracted histories).
///
///          | Stage (TU)                          | Reads                                    | Publishes           |
///          | :---------------------------------- | :--------------------------------------- | :------------------ |
///          | `addFrameSetup` (DeferredRenderer)  | `RenderFrameInputs`                      | `DeferredViewData`  |
///          | `addCullingPasses` (Culling)        | `DeferredViewData`, `GpuScene`           | `CullingData`       |
///          | `addShadowPasses` (Shadow)          | `DeferredViewData`, `CullingData`        | `ShadowData`        |
///          | `addGeometryPasses` (Geometry)      | `DeferredViewData`, `CullingData`        | `SceneTextures`     |
///          | `addHZBPasses` (Culling)            | `DeferredViewData`, `SceneTextures`      |                     |
///          | `addLightingPasses` (Lighting)      | view, `SceneTextures`, `ShadowData`      | `LightingData`      |
///          | `addPostProcessPasses` (PostProcess)| view, `SceneTextures`, `LightingData`    | `PostProcessData`   |
///          | `addOutputPasses` (DebugOutput)     | every contract above, `SceneViewOutput`  | `SceneTextures` color |
///
///          A stage adds its passes after every producer it reads, which is all RDG needs to derive the edges; the
///          waves (and async overlap) come from those edges, not from the order of the stages.

namespace gp::renderer::deferred
{

using gp::rdg::PipelineHandle;
using gp::rdg::RDGBufferHandle;
using gp::rdg::RDGPassBuilder;
using gp::rdg::RDGPassExecutionContext;
using gp::rdg::RDGPassFlags;
using gp::rdg::RDGSRVHandle;
using gp::rdg::RDGTextureHandle;
using gp::rdg::RDGUAVHandle;
using gp::rdg::RuntimePSOCache;
using gp::rdg::RuntimeShaderRegistry;
using gp::rdg::ShaderAssetHandle;
using gp::rhi::command::RenderTargetLoadAction;
using gp::rhi::command::RenderTargetStoreAction;
using gp::rhi::resource::TextureCreateDesc;
using gp::rhi::resource::TextureCreateFlags;
using gp::rhi::sync::ResourceAccess;

/// @brief `IndirectDrawCounts` slot index holding the Pass 2 newly disoccluded draw count (`1 + 4 = 5`).
inline constexpr gp::UInt32 kDisoccludedCountSlot = 1u + DeferredRenderer::kShadowCascadeCount;

/// @brief Total `UInt32` entries in `IndirectDrawCounts` (main view + 4 shadow cascades + Pass 2 disoccluded).
inline constexpr gp::UInt32 kIndirectCountSlotCount = kDisoccludedCountSlot + 1u;

/// @brief Screen tile edge, in pixels, of the light culling grid (`GP_LIGHT_TILE_SIZE`).
inline constexpr gp::UInt32 kLightTileSize = 16u;

/// @brief `UInt32` slots per tile: slot 0 holds the count, the rest light indices (`GP_MAX_LIGHTS_PER_TILE`).
inline constexpr gp::UInt32 kMaxLightsPerTile = 64u;

/// @brief Formats of the four G-buffer targets, in MRT order (A: albedo, B: normal, C: metallic/roughness/AO, D:
/// emissive).
inline constexpr gp::rhi::PixelFormat kGBufferFormats[4u] = { gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                              gp::rhi::PixelFormat::R10G10B10A2_UNorm,
                                                              gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                              gp::rhi::PixelFormat::R16G16B16A16_Float };

/// @brief Color targets sampled later (`RenderTargetable | ShaderResource`).
inline constexpr TextureCreateFlags kRenderTarget =
    TextureCreateFlags::RenderTargetable | TextureCreateFlags::ShaderResource;

/// @brief Compute-written textures sampled later (`ShaderResource | UAV`).
inline constexpr TextureCreateFlags kStorage = TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;

/// @brief Read-write structured buffers.
inline constexpr gp::rhi::resource::BufferUsageFlags kStructuredRW =
    gp::rhi::resource::BufferUsageFlags::StructuredBuffer | gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
    gp::rhi::resource::BufferUsageFlags::ShaderResource;

/// @brief Read-write structured buffers also consumed as indirect draw arguments.
inline constexpr gp::rhi::resource::BufferUsageFlags kIndirectRW =
    kStructuredRW | gp::rhi::resource::BufferUsageFlags::DrawIndirect;

/// @brief Everything a pass body needs to resolve shaders and pipelines; pointers into the persistent host.
struct PassResources
{
    const RuntimeShaderRegistry* shaders{ nullptr };
    RuntimePSOCache* pipelines{ nullptr };
};

/// @brief One point light as the lighting passes pack it.
struct ShadedPointLight
{
    gp::Float32 position[3]{};                  ///< World-space position.
    gp::Float32 radius{ 1.0f };                 ///< Distance at which the contribution reaches zero.
    gp::Float32 color[3]{ 1.0f, 1.0f, 1.0f };   ///< Linear RGB color.
    gp::Float32 intensity{ 1.0f };              ///< Scale of `color`.
};

/// @brief The frame's camera, sun, point lights and scene, resolved once from `RenderFrameInputs` by `addFrameSetup`.
/// @details Lives on the blackboard, so pass data can keep a pointer to it for the whole frame. Matrices are
///          column-major, depth `[0, 1]`, unjittered.
struct ShadedView
{
    GP_RDG_BLACKBOARD_STRUCT(ShadedView);

    gp::Float32 viewProjection[16]{};          ///< `clipFromView * viewFromWorld`.
    gp::Float32 inverseViewProjection[16]{};   ///< Inverse of `viewProjection`.
    gp::Float32 prevViewProjection[16]{};      ///< Last frame's `viewProjection` (valid when `hasPrevViewProjection`).
    bool hasPrevViewProjection{ false };       ///< False on the first frame and on camera cuts.
    gp::Float32 nearPlane{ 0.1f };             ///< Camera near plane.
    gp::Float32 farPlane{ 100.0f };            ///< Camera far plane.
    gp::Float32 tanHalfFov{ 0.57735f };        ///< Tangent of half vertical FOV for screen-space LOD projection.
    gp::Float32 deltaTime{ 1.0f / 60.0f };     ///< Frame delta time in seconds.
    gp::UInt32 frameIndex{ 0u };               ///< Monotonic frame counter (TAA jitter sequence).
    gp::Float32 cameraPosition[3]{};           ///< World-space camera position.
    gp::Float32 sunDirection[3]{ 0.0f, 1.0f, 0.0f };   ///< Unit direction toward the sun.
    gp::Float32 sunIntensity{ 0.0f };                  ///< Sun illuminance scale (0: no directional light).
    gp::Float32 ambientIntensity{ 1.0f };              ///< Hemispherical ambient scale.
    bool isWireframe{ false };                         ///< Wireframe geometry passes.
    BufferVisualization visualization{ BufferVisualization::Off };   ///< Buffer shown instead of the lit image.
    gp::Float32 visualizationDepthRange{ 15.0f };   ///< Eye distance the depth visualization maps to black.
    gp::Name debugInspectTexture{};                 ///< RDG texture shown fullscreen (none: disabled).
    RenderInstanceHandle selectedInstance{};        ///< Instance outlined by `SelectionOutline` (invalid: none).
    ShadedPointLight lights[kMaxSceneLights]{};     ///< Legacy capped point-light mirror for inline `$Globals`.
    gp::UInt32 lightCount{ 0u };                    ///< Valid entries of `lights` (<= `kMaxSceneLights`).
    gp::ConstVectorView<GpuLight>
        analyticLights{};   ///< Unbounded view of all scene analytic lights (directional/point/spot/area).
    const RenderScene* scene{ nullptr };              ///< Instances (mirrored into `gpuScene` by `addCullingPasses`).
    const GpuResourceManager* resources{ nullptr };   ///< Geometry pool, materials and textures.
    const GpuScene* gpuScene{ nullptr };              ///< The renderer's GPU Scene.
};

/// @brief Vertex- and pixel-stage views of a scene raster pass: GPU Scene buffers, global material table, split
///        vertex streams, and optional cluster rasterization streams (`RND-805`).
struct SceneGeometryViews
{
    RDGSRVHandle materialTable{};        ///< Structured `GpuMaterial` table (read by pixel stages).
    RDGSRVHandle worldFromLocal{};       ///< Structured `PackedTransform3x4`.
    RDGSRVHandle prevWorldFromLocal{};   ///< Structured `PackedTransform3x4`.
    RDGSRVHandle positions{};            ///< Raw `Position` stream.
    RDGSRVHandle tangentFrames{};        ///< Raw `TangentFrame` stream.
    RDGSRVHandle uv0{};                  ///< Raw `UV0` stream.
    RDGSRVHandle instanceData{};         ///< Structured `SceneInstanceData` (stream offsets + material index).
    RDGSRVHandle meshlets{};             ///< Structured `Meshlet` descriptors (cluster path).
    RDGSRVHandle meshletVertices{};      ///< Raw `UInt32` meshlet vertex remap (cluster path).
    RDGSRVHandle meshletTriangles{};     ///< Raw `UInt8` packed local triangles (cluster path).
    RDGSRVHandle visibleClusters{};      ///< Structured `VisibleCluster` compacted table (cluster path).
    RDGSRVHandle drawClusterArgs{};      ///< Structured `DrawIndirectParameters` table (mesh shader path).
    RDGSRVHandle pagePoolBuffer{};       ///< Raw `GeometryPagePool` byte buffer (`VisBufferRaster.hlsl`).
    RDGSRVHandle clusterPageFixups{};    ///< Structured `ClusterPageFixupEntry` table (`VisBufferRaster.hlsl`).
    RDGSRVHandle pageResidencyTable{};   ///< Structured `PageResidencyEntry` table (`VisBufferRaster.hlsl`).

    /// @brief Returns true when every view exists (false on frames without a shaded view).
    [[nodiscard]] bool isValid() const noexcept
    {
        return materialTable.isValid() && worldFromLocal.isValid() && prevWorldFromLocal.isValid() &&
               positions.isValid() && tangentFrames.isValid() && uv0.isValid() && instanceData.isValid();
    }

    /// @brief Returns true when every cluster rasterization view exists.
    [[nodiscard]] bool isClusterValid() const noexcept
    {
        return isValid() && meshlets.isValid() && meshletVertices.isValid() && meshletTriangles.isValid() &&
               visibleClusters.isValid();
    }
};

/// @brief Pass data of the scene-geometry passes (shadow cascades, depth pre-pass, G-buffer).
struct GeometryPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    gp::Float32 viewProjection[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    RDGBufferHandle indirectCounts{};
    SceneGeometryViews geometry{};
    gp::UInt32 viewSlot{ 0u };
    gp::UInt32 countSlot{ 0u };
    gp::UInt32 indirectViewStride{ 1u };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    bool useClusterPath{ false };
    bool useMeshShader{ false };
    bool isVisBuffer{ false };
};

/// @brief Per-frame view contract published by `addFrameSetup`, read by every other stage.
/// @details `view` is null when the frame cannot shade (no `ShadedView`, or incomplete shaders); the stages then
///          keep the graph shape and record clears.
struct DeferredViewData
{
    GP_RDG_BLACKBOARD_STRUCT(DeferredViewData);

    /// @brief Settings snapshot taken once per frame, so every stage sees the same values.
    DeferredRendererSettings settings{};

    /// @brief Shader registry and PSO cache, or nulls when not shading.
    PassResources resources{};

    /// @brief Scene view to shade, or null.
    const ShadedView* view{ nullptr };

    /// @brief Render width in pixels (at least 1).
    gp::UInt32 width{ 1u };

    /// @brief Render height in pixels (at least 1).
    gp::UInt32 height{ 1u };

    /// @brief Pipeline variant index: solid (`0`) or wireframe (`1`).
    gp::UInt32 fill{ 0u };

    /// @brief Shadow cascade edge in texels (at least 64).
    gp::UInt32 shadowMapSize{ 256u };

    /// @brief True when the Halton sub-pixel jitter is applied this frame.
    bool useCameraJitter{ false };

    /// @brief True when `BufferVisualization` replaces `Tonemap`.
    bool isVisualizing{ false };

    /// @brief True when an RDG texture inspect was requested (and its shader exists).
    bool hasDebugInspectRequest{ false };

    /// @brief True when `r.Cluster.UseMeshShaders` (or settings) requests `VK_EXT_mesh_shader` cluster rasterization
    ///        and the active RHI supports mesh shaders.
    bool useClusterMeshShaders{ false };

    /// @brief True when `r.Renderer.UseVisBuffer` (or settings / VisBuffer debug view) enables Visibility Buffer
    ///        rasterization into `SceneTextures::visibilityBuffer`.
    bool useVisibilityBuffer{ false };

    /// @brief True when HW + SW hybrid cluster rasterization (`MicropolyRaster.hlsl` + `VisBufferMerge.hlsl`) is
    ///        active this frame (requires `useVisibilityBuffer`, `supportsBufferAtomicInt64`, and non-wireframe fill).
    bool useSwRaster{ false };

    /// @brief Jittered view-projection of the raster passes.
    gp::Float32 jitteredViewProj[16]{};

    /// @brief Inverse of `jitteredViewProj`.
    gp::Float32 invJitteredViewProj[16]{};

    /// @brief Unjittered inverse view-projection (TAA sky reprojection).
    gp::Float32 unjitteredInvViewProj[16]{};

    /// @brief Previous frame's unjittered view-projection (current when there is none).
    gp::Float32 prevUnjitteredViewProj[16]{};

    /// @brief Light view-projection of each shadow cascade (also used by GPU culling, which runs before the shadows).
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};

    /// @brief View-space far distance of each cascade.
    gp::Float32 cascadeSplits[4]{};
};

/// @brief GPU culling output published by `addCullingPasses`.
struct CullingData
{
    GP_RDG_BLACKBOARD_STRUCT(CullingData);

    /// @brief Compacted `DrawIndexedIndirectParameters`: main view at `[0, indirectViewStride)`, cascade `c` at
    ///        `[(1 + c) * indirectViewStride, ...)`. Each record's `startInstanceLocation` is its GPU Scene draw index.
    RDGBufferHandle indirectDrawArgs{};

    /// @brief `UInt32` draw counts per view (`kIndirectCountSlotCount` entries: main + 4 cascades + Pass 2
    /// disoccluded),
    ///        consumed by `drawIndirectCount`.
    RDGBufferHandle indirectDrawCounts{};

    /// @brief Compacted `DrawIndexedIndirectParameters` for Pass 2 newly disoccluded draws (`DepthPrePassPass2`).
    RDGBufferHandle disoccludedIndirectArgs{};

    /// @brief `UInt32` GPU Scene draw indices occluded in Pass 1 and re-tested by `InstanceCullPass2`.
    RDGBufferHandle pass1OccludedIndices{};

    /// @brief Single `UInt32` atomic count of Pass-1-occluded draws in `pass1OccludedIndices`.
    RDGBufferHandle pass1OccludedCount{};

    /// @brief Number of live GPU Scene draws for this frame.
    gp::UInt32 instanceCount{ 0u };

    /// @brief Single `UInt32` atomic workgroup completion counter for single-pass full-chain `BuildHZB`, zeroed by
    ///        `SceneUpload` and reset by the final workgroup inside `BuildHZB.hlsl`.
    RDGBufferHandle hzbSpdCounter{};

    /// @brief Allocated indirect argument slots per view (`>= max(1, drawCount)`).
    gp::UInt32 indirectViewStride{ 1u };

    /// @brief Current allocated capacity of the GPU Scene instance SoA buffers.
    gp::UInt32 gpuSceneCapacity{ GpuScene::kInitialCapacity };

    /// @brief Current allocated capacity of the global GPU material table buffer.
    gp::UInt32 materialTableCapacity{ GpuScene::kInitialMaterialCapacity };

    /// @brief GPU Scene buffers imported into the graph, indexed by `GpuSceneBuffer`, after this frame's scatter
    /// upload.
    RDGBufferHandle gpuScene[static_cast<gp::UInt32>(GpuSceneBuffer::Count)]{};

    /// @brief Returns one GPU Scene buffer handle.
    /// @param[in] buffer Which buffer.
    /// @return Its graph handle (invalid if the GPU Scene could not be created).
    [[nodiscard]] RDGBufferHandle getGpuScene(const GpuSceneBuffer buffer) const noexcept
    {
        return gpuScene[static_cast<gp::UInt32>(buffer)];
    }

    /// @brief Global AoS GPU material table buffer imported into the graph after this frame's material upload.
    RDGBufferHandle materialTable{};

    /// @brief `GeometryPool` vertex streams imported into the graph (invalid without a shaded view).
    RDGBufferHandle positions{};
    RDGBufferHandle tangentFrames{};
    RDGBufferHandle uv0{};

    /// @brief `GeometryPool` meshlet descriptors, bounds, vertex remap, and local triangles imported for cluster
    /// passes.
    RDGBufferHandle meshlets{};
    RDGBufferHandle meshletBounds{};
    RDGBufferHandle meshletVertices{};
    RDGBufferHandle meshletTriangles{};
    gp::UInt32 meshletCapacity{ 0u };
    bool allInstancesHaveMeshlets{ false };

    /// @brief Compacted `VisibleCluster` records emitted by `ClusterCull` (Pass 1 + Pass 2).
    RDGBufferHandle visibleClusters{};

    /// @brief Compacted `DrawIndirectParameters` for all visible clusters (`kClusterCullCountSlotVisible`).
    RDGBufferHandle clusterIndirectArgs{};

    /// @brief Compacted `DrawIndirectParameters` for Pass 2 disoccluded clusters (`kClusterCullCountSlotDisoccluded`).
    RDGBufferHandle disoccludedClusterArgs{};

    /// @brief `UInt32` atomic cluster counts (`kClusterCullCountSlotCount` entries) for `drawIndirectCount`.
    RDGBufferHandle clusterIndirectCounts{};

    /// @brief `OccludedClusterRecord` list written by Pass 1 `ClusterCull` and re-tested by `ClusterCullPass2`.
    RDGBufferHandle pass1OccludedClusters{};

    /// @brief Single `UInt32` atomic count of Pass-1-occluded clusters.
    RDGBufferHandle pass1OccludedClusterCount{};

    /// @brief `ClusterCullStats` GPU atomic counters (8 `UInt32` entries).
    RDGBufferHandle clusterStats{};

    /// @brief Compacted `VisibleCluster` slot indices routed to compute software rasterization (Pass 1, `RND-1101`).
    RDGBufferHandle swClusterIndices{};

    /// @brief Compacted `VisibleCluster` slot indices for Pass 2 disoccluded SW clusters (`NG-402`).
    RDGBufferHandle disoccludedSwClusterIndices{};

    /// @brief Indirect compute dispatch args `{ pass1Count, 1, 1, pass2Count, 1, 1 }` for `MicropolyRaster` (`NG-402`).
    RDGBufferHandle swIndirectArgs{};

    /// @brief Allocated capacity of `visibleClusters`, `clusterIndirectArgs`, and `pass1OccludedClusters`.
    gp::UInt32 maxVisibleClusters{ kDefaultMaxVisibleClusters };

    /// @brief True when continuous GPU Cluster DAG traversal (`ClusterDagTraverse.hlsl`) replaces `ClusterCull`.
    bool useClusterDag{ false };

    /// @brief Persistent `GpuSceneDagInstances` buffer imported into the graph
    /// (`StructuredBuffer<ClusterDagInstanceRecord>`).
    RDGBufferHandle dagInstances{};
    gp::UInt32 dagInstanceCount{ 0u };

    /// @brief `GeometryPool` Cluster DAG arenas imported for `ClusterDagTraverse.hlsl`.
    RDGBufferHandle clusterNodes{};
    RDGBufferHandle clusterGroups{};
    RDGBufferHandle clusterSourceGroups{};
    RDGBufferHandle clusterPageFixups{};
    gp::UInt32 clusterNodeCapacity{ 0u };
    gp::UInt32 clusterGroupCapacity{ 0u };

    /// @brief Virtual geometry page pool (`GeometryPagePool`) and streaming feedback ring (`NG-304` / `NG-305`).
    RDGBufferHandle pagePoolBuffer{};
    RDGBufferHandle pageResidencyTable{};
    RDGBufferHandle pageFeedbackRing{};
    gp::UInt32 clusterPageFixupCapacity{ 1u };
    gp::UInt32 pageResidencyCapacity{ 1u };
    bool usePageStreaming{ false };

    /// @brief Transient bounded node queues of the level-batched DAG traversal (`ClusterDagTraversalPasses.hpp`).
    /// @details `dagQueueA` / `dagQueueB` ping-pong between dispatches; each dispatch publishes its own
    ///          `dagLevelArgs[dispatchIndex]`, so a level's args are written exactly once per traversal.
    RDGBufferHandle dagQueueA{};
    RDGBufferHandle dagQueueB{};
    RDGBufferHandle dagInstanceArgs{};
    RDGBufferHandle dagLevelArgs[kClusterDagTraverseDispatchCount]{};
    RDGBufferHandle pass1OccludedNodes{};
    RDGBufferHandle pass1OccludedNodeArgs{};
    gp::UInt32 maxDagQueueItems{ kDefaultMaxVisibleClusters };
};

/// @brief Returns the number of draws a frame renders: one per GPU Scene instance.
/// @param[in] view Shaded view.
/// @return Draw count.
[[nodiscard]] inline gp::UInt32 getSceneDrawCount(const ShadedView& view) noexcept
{
    return (view.gpuScene != nullptr) ? view.gpuScene->getInstanceCount() : 0u;
}

/// @brief Returns the number of groups covering `pixels` for a group edge of `groupSize`.
[[nodiscard]] constexpr gp::UInt32 getGroupCount(const gp::UInt32 pixels, const gp::UInt32 groupSize) noexcept
{
    return (pixels + groupSize - 1u) / groupSize;
}

/// @brief Returns the number of tiles covering `pixels`.
[[nodiscard]] constexpr gp::UInt32 getTileCount(const gp::UInt32 pixels) noexcept
{
    return getGroupCount(pixels, kLightTileSize);
}

/// @brief Returns the power-of-two Hi-Z pyramid mip-0 extent for `pixels`.
/// @param[in] pixels Render width or height.
/// @return HZB mip-0 edge in texels (`[1, kMaxHzbExtent]`).
[[nodiscard]] constexpr gp::UInt32 getHzbExtent(const gp::UInt32 pixels) noexcept
{
    return computeHzbExtent(pixels);
}

/// @brief Column-major 4x4 product `lhs * rhs`.
/// @param[in] lhs Left matrix.
/// @param[in] rhs Right matrix.
/// @param[out] outResult Product; must not alias the inputs.
void multiplyColumnMajor(
    const gp::Float32 (&lhs)[16], const gp::Float32 (&rhs)[16], gp::Float32 (&outResult)[16]
) noexcept;

/// @brief Transforms a 3D point `(x, y, z, 1)` by column-major 4x4 `matrix` with perspective divide.
/// @param[in] matrix Column-major transform.
/// @param[in] x Point x.
/// @param[in] y Point y.
/// @param[in] z Point z.
/// @param[out] outPoint Transformed point after the divide.
void transformPointPerspective(
    const gp::Float32 (&matrix)[16], gp::Float32 x, gp::Float32 y, gp::Float32 z, gp::Float32 (&outPoint)[3]
) noexcept;

/// @brief Computes four texel-snapped directional shadow cascade view-projection matrices from the camera frustum.
/// @param[in] view Camera and sun.
/// @param[in] shadowMapSize Cascade edge in texels (texel snapping).
/// @param[in] shadowMaxDistance World distance covered by the cascades.
/// @param[out] outCascadeVP Light view-projection per cascade.
/// @param[out] outCascadeSplits View-space far distance per cascade.
void computeShadowCascades(
    const ShadedView& view,
    gp::UInt32 shadowMapSize,
    gp::Float32 shadowMaxDistance,
    gp::Float32 (&outCascadeVP)[DeferredRenderer::kShadowCascadeCount][16],
    gp::Float32 (&outCascadeSplits)[4]
) noexcept;

/// @brief Records the indirect draws of a scene-geometry pass (shadow cascade, depth pre-pass, or G-buffer).
/// @param[in] ctx Execution context of the pass.
/// @param[in] data Pass data built at setup.
void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept;

/// @brief Declares a vertex-stage read of the GPU Scene buffers and the vertex streams, and returns their views.
/// @param[in,out] passBuilder Builder of the reading raster pass.
/// @param[in] culling Culling output; its handles are invalid when the frame has no shaded view.
/// @return Views of the pass, all invalid when `culling` carries no scene.
[[nodiscard]] SceneGeometryViews readSceneGeometry(RDGPassBuilder& passBuilder, const CullingData& culling) noexcept;

/// @brief Declares cluster rasterization SRVs on `passBuilder` into `views` (`GeometryPasses.cpp` /
/// `ShadowPasses.cpp`).
/// @param[in,out] passBuilder Builder of the reading cluster raster pass.
/// @param[in] culling Culling output containing cluster arenas and `visibleClusters`.
/// @param[in] drawClusterArgsBuffer Indirect draw args buffer (bound as SRV on mesh shader path).
/// @param[in] useMeshShader True when binding for `VK_EXT_mesh_shader`.
/// @param[in,out] views Target views populated with cluster SRVs.
void readClusterGeometryViews(
    RDGPassBuilder& passBuilder,
    const CullingData& culling,
    RDGBufferHandle drawClusterArgsBuffer,
    bool useMeshShader,
    SceneGeometryViews& views
) noexcept;

/// @brief Describes a UAV over mip 0 of a 2D texture.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DUAVDesc() noexcept;

/// @brief Describes a UAV over one mip of a 2D texture.
/// @param[in] mipLevel Mip to view.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DMipUAVDesc(gp::UInt32 mipLevel) noexcept;

/// @brief Describes an SRV over a structured buffer.
/// @param[in] stride Element size in bytes.
/// @param[in] count Element count.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeStructuredBufferSRVDesc(gp::UInt32 stride, gp::UInt32 count) noexcept;

/// @brief Describes a UAV over a structured buffer.
/// @param[in] stride Element size in bytes.
/// @param[in] count Element count.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeStructuredBufferUAVDesc(gp::UInt32 stride, gp::UInt32 count) noexcept;

/// @brief Describes a 2D render-resolution target cleared to black.
/// @param[in] name Debug name.
/// @param[in] width Width in pixels.
/// @param[in] height Height in pixels.
/// @param[in] format Pixel format.
/// @param[in] flags Creation flags.
/// @return Texture description.
[[nodiscard]] gp::rhi::resource::TextureDesc makeTargetDesc(
    const char* name, gp::UInt32 width, gp::UInt32 height, gp::rhi::PixelFormat format, TextureCreateFlags flags
) noexcept;

}   // namespace gp::renderer::deferred
