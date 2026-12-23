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
#include "deferred/SceneTextures.hpp"   // IWYU pragma: keep
#include "gi/GiTypes.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "pipeline/SamplerState.hpp"
#include "resources/BufferCreateDesc.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuMatrixPacking.hpp"   // IWYU pragma: keep
#include "scene/GpuScene.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shadows/ShadowCascades.hpp"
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

/// @brief Thread-group edge, in pixels, of the full-screen lighting and histogram dispatches (`GP_SCREEN_TILE_SIZE`).
inline constexpr gp::UInt32 kScreenTileSize = 16u;

/// @brief Number of G-buffer render targets (`GBuffer.hlsl`).
inline constexpr gp::UInt32 kGBufferTargetCount = 5u;

/// @brief Formats of the G-buffer targets, in MRT order (A: albedo, B: normal, C: metallic/roughness/AO, D: emissive,
///        E: material AOV, the material index + shading tangent `MaterialClosures.hlsli` rebuilds closures from).
inline constexpr gp::rhi::PixelFormat kGBufferFormats[kGBufferTargetCount] = { gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                                               gp::rhi::PixelFormat::R10G10B10A2_UNorm,
                                                                               gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                                               gp::rhi::PixelFormat::R16G16B16A16_Float,
                                                                               gp::rhi::PixelFormat::R32G32_UInt };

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

/// @brief The frame's camera, sun, point lights and scene, resolved once from `RenderFrameInputs` by `addFrameSetup`.
/// @details Lives on the blackboard, so pass data can keep a pointer to it for the whole frame. Matrices use the
///          column-vector convention (`clip = M * p`), Reverse-Z depth `[0, 1]`, unjittered; passes convert them with
///          `rendercore::toGpuColumnMajor` only when they fill a GPU struct.
struct ShadedView
{
    GP_RDG_BLACKBOARD_STRUCT(ShadedView);

    math::Matrix4x4F viewProjection{};          ///< `clipFromView * viewFromWorld`.
    math::Matrix4x4F inverseViewProjection{};   ///< Inverse of `viewProjection`.
    math::Matrix4x4F prevViewProjection{};      ///< Last frame's `viewProjection` (valid when `hasPrevViewProjection`).
    bool hasPrevViewProjection{ false };        ///< False on the first frame and on camera cuts.
    gp::Float32 nearPlane{ 0.1f };              ///< Camera near plane.
    gp::Float32 farPlane{ 100.0f };             ///< Camera far plane.
    gp::Float32 tanHalfFov{ 0.57735f };         ///< Tangent of half vertical FOV for screen-space LOD projection.
    gp::Float32 deltaTime{ 1.0f / 60.0f };      ///< Frame delta time in seconds.
    gp::Float32 timeSeconds{ 0.0f };            ///< Compiled materials' `Time` input.
    gp::Float32 materialTextureMipBias{ 0.0f };        ///< Compiled-material texture gradient scale (`log2`).
    gp::UInt32 frameIndex{ 0u };                       ///< Monotonic frame counter (TAA jitter sequence).
    gp::Float32 cameraPosition[3]{};                   ///< World-space camera position.
    gp::Float32 sunDirection[3]{ 0.0f, 1.0f, 0.0f };   ///< Unit direction toward the first directional light.
    gp::Float32 sunIrradiance[3]{};                    ///< Its RGB illuminance at the camera (0: none).
    gp::Float32 ambientIntensity{ 1.0f };              ///< Hemispherical ambient scale.
    ExposureMode exposureMode{ ExposureMode::Auto };   ///< Metered or fixed exposure.
    gp::Float32 manualEV100{ 0.0f };                   ///< Exposure value of `ExposureMode::Manual`.
    bool isWireframe{ false };                         ///< Wireframe geometry passes.
    BufferVisualization visualization{ BufferVisualization::Off };   ///< Buffer shown instead of the lit image.
    gp::Float32 visualizationDepthRange{ 15.0f };   ///< Eye distance the depth visualization maps to black.
    gp::Name debugInspectTexture{};                 ///< RDG texture shown fullscreen (none: disabled).
    gp::UInt32 debugInspectVersion{ 0u };           ///< Its writer to show the content after (0: final content).
    RenderInstanceHandle selectedInstance{};        ///< Instance outlined by `SelectionOutline` (invalid: none).
    gp::ConstVectorView<GpuLight>
        analyticLights{};   ///< Unbounded view of all scene analytic lights (directional/point/spot/area).
    const RenderScene* scene{ nullptr };              ///< Instances (mirrored into `gpuScene` by `addCullingPasses`).
    const GpuResourceManager* resources{ nullptr };   ///< Geometry pool, materials and textures.
    const GpuScene* gpuScene{ nullptr };              ///< The renderer's GPU Scene.
};

/// @brief Vertex- and mesh-stage shader parameters of every scene raster pass.
/// @details One struct serves every scene vertex and mesh shader (`SceneDrawData.hlsli`, `ClusterGeometry.hlsl`,
///          `ClusterVelocity.hlsl`, `VisBufferRaster.hlsl`): they share these names, and each binds only the members it
///          declares, at the slot it reflects. Cluster members stay null off the cluster path, page-streaming members
///          without page streaming.
GP_BEGIN_SHADER_PARAMS(SceneVertexParams)
GP_SRV_BUFFER(gVertexPositions)       ///< Raw `Position` stream.
GP_SRV_BUFFER(gVertexTangentFrames)   ///< Raw `TangentFrame` stream.
GP_SRV_BUFFER(gVertexUV0)             ///< Raw `UV0` stream.
GP_SRV_BUFFER(gWorldFromLocal)        ///< Structured `PackedTransform3x4`.
GP_SRV_BUFFER(gInstancePayload)       ///< Structured `float4` instance payload (last frame's transform).
GP_SRV_BUFFER(gInstanceData)          ///< Structured `SceneInstanceData` (stream offsets + material index).
GP_SRV_BUFFER(gMeshlets)              ///< Structured `Meshlet` descriptors (cluster path).
GP_SRV_BUFFER(gMeshletVertices)       ///< Raw `UInt32` meshlet vertex remap (cluster path).
GP_SRV_BUFFER(gMeshletTriangles)      ///< Raw `UInt8` packed local triangles (cluster path).
GP_SRV_BUFFER(gVisibleClusters)       ///< Structured `VisibleCluster` compacted table (cluster path).
GP_SRV_BUFFER(gDrawClusterArgs)       ///< Structured `DrawIndirectParameters` table (mesh shader path).
GP_SRV_BUFFER(gGeometryPagePool)      ///< Raw `GeometryPagePool` byte buffer (`VisBufferRaster.hlsl`).
GP_SRV_BUFFER(gClusterPageFixups)     ///< Structured `ClusterPageFixupEntry` table (`VisBufferRaster.hlsl`).
GP_SRV_BUFFER(gPageResidencyTable)    ///< Structured `PageResidencyEntry` table (`VisBufferRaster.hlsl`).
GP_SRV_BUFFER(gMaterialTable)         ///< Structured `GpuMaterial` table (compiled-material vertex stages).
GP_SAMPLER(gMaterialSampler)          ///< Material texture sampler (compiled-material vertex stages).
GP_SRV_BUFFER(gMaterialParameters)    ///< Raw compiled-material parameter blocks (compiled-material vertex stages).
GP_END_SHADER_PARAMS()

/// @brief Pixel-stage shader parameters of every scene raster pass: the material table and its sampler.
GP_BEGIN_SHADER_PARAMS(SceneMaterialParams)
GP_SRV_BUFFER(gMaterialTable)        ///< Structured `GpuMaterial` table.
GP_SAMPLER(gMaterialSampler)         ///< Material texture sampler.
GP_SRV_BUFFER(gMaterialParameters)   ///< Raw compiled-material parameter blocks (compiled masked pixel stages).
GP_END_SHADER_PARAMS()

/// @brief Shader parameters a scene raster pass binds: the vertex (or mesh) stage and the pixel stage.
struct SceneGeometryViews
{
    SceneVertexParams vertex{};       ///< Vertex- or mesh-stage parameters.
    SceneMaterialParams material{};   ///< Pixel-stage parameters.

    /// @brief Returns true when every scene view exists (false on frames without a shaded view).
    [[nodiscard]] bool isValid() const noexcept
    {
        return material.gMaterialTable.isValid() && vertex.gWorldFromLocal.isValid() &&
               vertex.gInstancePayload.isValid() && vertex.gVertexPositions.isValid() &&
               vertex.gVertexTangentFrames.isValid() && vertex.gVertexUV0.isValid() && vertex.gInstanceData.isValid();
    }

    /// @brief Returns true when every cluster rasterization view exists.
    [[nodiscard]] bool isClusterValid() const noexcept
    {
        return isValid() && vertex.gMeshlets.isValid() && vertex.gMeshletVertices.isValid() &&
               vertex.gMeshletTriangles.isValid() && vertex.gVisibleClusters.isValid();
    }
};

/// @brief Pass data of the scene-geometry passes (shadow cascades, depth pre-pass, G-buffer).
struct GeometryPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    math::Matrix4x4F viewProjection{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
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

    /// @brief True when the live path tracer runs this frame: requested, inline ray tracing supported, and its pipeline
    ///        built. Enables `RayTracingSceneExtension` before the scene extensions update.
    bool usePathTracing{ false };

    /// @brief True when path tracing runs as the unbiased reference (setting or `r.PathTracing.ReferenceMode`).
    bool isPathTracingReference{ false };

    /// @brief Active global illumination method resolved from `r.Gi.Method` for this frame.
    GiMethod giMethod{ GiMethod::None };

    /// @brief True when `r.Shadow.Virtual.Enable` (or `settings.enableVirtualShadowMaps`) activates the Virtual Shadow
    ///        Maps physical page pool this frame.
    bool useVirtualShadowMaps{ false };

    /// @brief Desired maximum physical 128x128 pages for the Virtual Shadow Map `Texture2DArray` pool.
    gp::UInt32 vsmMaxPhysicalPages{ kVsmDefaultMaxPhysicalPages };

    /// @brief Jittered view-projection of the raster passes.
    math::Matrix4x4F jitteredViewProj{};

    /// @brief Inverse of `jitteredViewProj`.
    math::Matrix4x4F invJitteredViewProj{};

    /// @brief Unjittered inverse view-projection (TAA sky reprojection).
    math::Matrix4x4F unjitteredInvViewProj{};

    /// @brief Previous frame's unjittered view-projection (current when there is none).
    math::Matrix4x4F prevUnjitteredViewProj{};

    /// @brief Unjittered view-projection culling tests against: the frozen camera's while `settings.freezeCulling`.
    math::Matrix4x4F cullViewProj{};

    /// @brief World-space position of the culling and LOD camera (frozen like `cullViewProj`).
    gp::Float32 cullCameraPosition[3]{};

    /// @brief Tangent of half the vertical FOV of the culling and LOD camera (frozen like `cullViewProj`).
    gp::Float32 cullTanHalfFov{ 0.57735f };

    /// @brief Light view-projection of each shadow cascade (also used by GPU culling, which runs before the shadows).
    math::Matrix4x4F cascadeViewProj[DeferredRenderer::kShadowCascadeCount]{};

    /// @brief Volumes that select each cascade's casters: `cascadeViewProj`, but the last one is the coarsest virtual
    ///        shadow map level when those are on. Its pages stay cached, so their casters must not turn with the
    ///        camera.
    math::Matrix4x4F shadowCullViewProj[DeferredRenderer::kShadowCascadeCount]{};

    /// @brief View-space far distance of each cascade.
    gp::Float32 cascadeSplits[4]{};

    /// @brief This frame's GPU message ring (`GpuMessaging.hlsli`), read back at the end of the output stage; invalid
    ///        when the frame cannot shade.
    RDGBufferHandle gpuMessages{};

    /// @brief This frame's shader print buffer (`ShaderPrint.hlsli`); invalid unless `settings.enableShaderPrint` and
    ///        the shader print shaders are set.
    RDGBufferHandle shaderPrint{};

    /// @brief Factor `SceneColorHDR` and everything resolved from it is stored with (`applyPreExposure`).
    gp::Float32 preExposure{ 1.0f };

    /// @brief `preExposure` of the previous frame, carried by its scene color histories.
    gp::Float32 prevPreExposure{ 1.0f };

    /// @brief Radiance to display color, as last read back: a few frames old, for limits and ranges only.
    gp::Float32 lastExposureScale{ 1.0f };

    /// @brief The sky: physical atmosphere, or the procedural sky and its sun.
    SkyCaptureInputs sky{};

    /// @brief The layered BSDF energy LUT (`EnergyConservation.hlsli`), read by every shading pass; invalid when the
    ///        frame cannot shade.
    RDGTextureHandle energyLut{};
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

    /// @brief Current `float4` capacity of the GPU Scene instance payload buffer.
    gp::UInt32 instancePayloadCapacity{ GpuScene::kInitialPayloadCapacity };

    /// @brief GPU Scene frame of this frame's sync; payload blocks written on another frame are stale.
    gp::UInt32 gpuSceneFrame{ 0u };

    /// @brief GPU Scene instance payload buffer (`StructuredBuffer<float4>`) after this frame's scatter upload.
    RDGBufferHandle instancePayload{};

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

    /// @brief Material parameter collection + compiled-material parameter blocks (`gMaterialParameters`).
    RDGBufferHandle materialParameters{};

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

    /// @brief Compacted `VisibleCluster` records emitted by `ClusterCull` (Pass 1 + Pass 2), shared by every view of a
    ///        multi-view DAG traversal (`getVisibleClusterCapacity()` records; the view index is in the flags).
    RDGBufferHandle visibleClusters{};

    /// @brief Compacted `DrawIndirectParameters` of the visible clusters, one `maxVisibleClusters` slice per view:
    ///        view `v` draws `[v * maxVisibleClusters, ...)` with the count in `getClusterDagViewCountSlot(v)`.
    RDGBufferHandle clusterIndirectArgs{};

    /// @brief Compacted `DrawIndirectParameters` for Pass 2 disoccluded clusters (`kClusterCullCountSlotDisoccluded`).
    RDGBufferHandle disoccludedClusterArgs{};

    /// @brief `UInt32` atomic cluster counts (`kClusterDagCountSlotCount` entries) for `drawIndirectCount`.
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

    /// @brief `MicropolyRaster` dispatch records `{ groupsX, groupsY, 1, count }` of Pass 1 and Pass 2 (`NG-402`).
    RDGBufferHandle swIndirectArgs{};

    /// @brief Clusters one view may draw: capacity of one `clusterIndirectArgs` slice, of `pass1OccludedClusters` and
    ///        of the software-raster lists.
    gp::UInt32 maxVisibleClusters{ kDefaultMaxVisibleClusters };

    /// @brief Views `visibleClusters` and `clusterIndirectArgs` are sized for (1, or main + cascades for DAG shadows).
    gp::UInt32 clusterViewSlices{ 1u };

    /// @brief Returns the record capacity of `visibleClusters` and `clusterIndirectArgs` over all views.
    /// @return `maxVisibleClusters * clusterViewSlices`.
    [[nodiscard]] gp::UInt32 getVisibleClusterCapacity() const noexcept
    {
        return maxVisibleClusters * clusterViewSlices;
    }

    /// @brief True when continuous GPU Cluster DAG traversal (`ClusterDagTraverse.hlsl`) replaces `ClusterCull`.
    bool useClusterDag{ false };

    /// @brief True when the shadow cascades are extra views of the main DAG traversal (view `1 + c` is cascade `c`).
    bool useClusterDagShadows{ false };

    /// @brief Persistent `GpuSceneDagInstances` buffer imported into the graph
    /// (`StructuredBuffer<ClusterDagInstanceRecord>`).
    RDGBufferHandle dagInstances{};
    gp::UInt32 dagInstanceCount{ 0u };

    /// @brief Spatial-hash seed culling of the DAG roots (`ClusterDagSeedCull.hlsl`); invalid when off.
    /// @details When set, `dagInstances` is a transient list Pass 1 compacts from `dagSourceInstances` (the full GPU
    ///          Scene list), keeping the instances with a draw slot set in `dagSeedMask`.
    RDGBufferHandle dagSourceInstances{};
    RDGBufferHandle dagSeedMask{};
    gp::UInt32 dagSeedMaskWordCount{ 0u };

    /// @brief GPU message ring the traversal reports overflows to (`DeferredViewData::gpuMessages`).
    RDGBufferHandle gpuMessages{};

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
    RDGBufferHandle pass1OccludedDagClusters{};
    RDGBufferHandle pass1OccludedDagClusterArgs{};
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

/// @brief Returns the number of `kScreenTileSize` tiles covering `pixels`.
[[nodiscard]] constexpr gp::UInt32 getTileCount(const gp::UInt32 pixels) noexcept
{
    return getGroupCount(pixels, kScreenTileSize);
}

/// @brief Returns the power-of-two Hi-Z pyramid mip-0 extent for `pixels`.
/// @param[in] pixels Render width or height.
/// @return HZB mip-0 edge in texels (`[1, kMaxHzbExtent]`).
[[nodiscard]] constexpr gp::UInt32 getHzbExtent(const gp::UInt32 pixels) noexcept
{
    return computeHzbExtent(pixels);
}

static_assert(
    DeferredRenderer::kShadowCascadeCount == kDirectionalShadowCascadeCount,
    "computeShadowCascades() fills exactly the renderer's cascades."
);

/// @brief Tells whether materials shade and rasterize through their compiled shaders (`r.Material.UseCompiled`).
/// @return The console variable, read on the render thread.
[[nodiscard]] bool isCompiledMaterialEnabled() noexcept;

/// @brief Records the indirect draws of a scene-geometry pass (shadow cascade, depth pre-pass, or G-buffer).
/// @param[in] ctx Execution context of the pass.
/// @param[in] data Pass data built at setup.
void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept;

/// @brief Creates the scene views every raster pass binds: GPU Scene buffers, vertex streams and the material table.
/// @details Declares no edge: each pass declares its reads through `declareSceneGeometry()`.
/// @param[in,out] builder Graph the views belong to.
/// @param[in] culling Culling output; its handles are invalid when the frame has no shaded view.
/// @param[in] materialSampler Sampler of the material textures.
/// @return Views of the pass, all invalid when `culling` carries no scene.
[[nodiscard]] SceneGeometryViews createSceneGeometryViews(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, gp::rhi::pipeline::SamplerState* materialSampler
) noexcept;

/// @brief Adds the cluster rasterization views to `views` (`GeometryPasses.cpp` / `ShadowPasses.cpp`).
/// @param[in,out] builder Graph the views belong to.
/// @param[in] culling Culling output containing cluster arenas and `visibleClusters`.
/// @param[in] drawClusterArgsBuffer Indirect draw args buffer (bound as SRV on mesh shader path).
/// @param[in] useMeshShader True when binding for `VK_EXT_mesh_shader`.
/// @param[in,out] views Target views populated with cluster SRVs.
void createClusterGeometryViews(
    gp::rdg::RDGBuilder& builder,
    const CullingData& culling,
    RDGBufferHandle drawClusterArgsBuffer,
    bool useMeshShader,
    SceneGeometryViews& views
) noexcept;

/// @brief Declares a scene raster pass's shader reads from `data.geometry`, through the vertex and pixel binding
///        tables.
/// @details A member is rejected when null only if the pass will draw with every view it needs; otherwise null
///          members are skipped, as on frames without a view or without page streaming.
/// @param[in,out] passBuilder Setup builder of the raster pass.
/// @param[in] data Pass data of the raster pass.
void declareSceneGeometry(RDGPassBuilder& passBuilder, const GeometryPassData& data) noexcept;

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
