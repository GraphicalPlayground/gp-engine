// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file GeometryPasses.cpp
/// @brief Geometry stage: depth pre-pass, 4-MRT G-buffer, and screen-space velocity, all drawn from the indirect
///        arguments of GPU culling. Publishes `SceneTextures`.
/// @details The G-buffer and velocity passes test depth with `Equal` against the pre-pass (zero overdraw) and only
///          read it, so they overlap the async compute passes that sample depth (`SSAO`, `BuildHZB`).

#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/FullscreenDraw.hpp"
#include "device/RHIGlobals.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "memory/Memory.hpp"            // IWYU pragma: keep
#include "pipeline/PipelineEnums.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/MeshShader.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterBinder.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/ShaderParameters.hpp"   // IWYU pragma: keep
#include "shaders/VertexShader.hpp"
#include "visbuffer/VisibilityBuffer.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `SceneGeometry.hlsli` (shadow cascades, depth pre-pass, and G-buffer vertex stages).
struct SceneViewGlobals
{
    gp::Float32 viewProj[16];
};

/// @brief `$Globals` of `Velocity.hlsl`.
struct VelocityViewGlobals
{
    gp::Float32 jitteredViewProj[16];
    gp::Float32 currUnjitteredViewProj[16];
    gp::Float32 prevUnjitteredViewProj[16];
};

/// @brief Vertex-stage constants of the scene geometry passes.
GP_BEGIN_SHADER_PARAMS(SceneViewConstants)
GP_CONSTANTS(SceneViewGlobals, globals)
GP_END_SHADER_PARAMS()

/// @brief Vertex-stage constants of the velocity pass.
GP_BEGIN_SHADER_PARAMS(VelocityConstants)
GP_CONSTANTS(VelocityViewGlobals, globals)
GP_END_SHADER_PARAMS()

/// @brief Pass data of the screen-space velocity pass: a scene raster draw with velocity constants.
struct VelocityPassData
{
    GeometryPassData draw{};         ///< Scene raster draw.
    VelocityConstants constants{};   ///< Current and previous view-projections.
};

/// @brief Shader parameters of `MicropolyRaster.hlsl:clearCS`.
GP_BEGIN_SHADER_PARAMS(SwRasterClearShaderParams)
GP_CONSTANTS(SwRasterParams, globals)
GP_UAV_BUFFER(gSwVisBuffer64)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `MicropolyRaster.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(SwRasterShaderParams)
GP_CONSTANTS(SwRasterParams, globals)
GP_SRV_BUFFER(gPositions)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gMeshlets)
GP_SRV_BUFFER(gMeshletVertices)
GP_SRV_BUFFER(gMeshletTriangles)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gSwClusterIndices)
GP_UAV_BUFFER(gSwVisBuffer64)
GP_SRV_BUFFER(gGeometryPagePool)
GP_SRV_BUFFER(gClusterPageFixups)
GP_SRV_BUFFER(gPageResidencyTable)
GP_SRV_BUFFER(gSwRasterArgs)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `VisBufferMerge.hlsl:mainPS`.
GP_BEGIN_SHADER_PARAMS(VisBufferMergeShaderParams)
GP_CONSTANTS(VisBufferMergeParams, globals)
GP_SRV_BUFFER(gSwVisBuffer64)
GP_END_SHADER_PARAMS()

/// @brief Pass data of `VisBufferMergePass*` (`Tonemap.hlsl:mainVS` + `VisBufferMerge.hlsl:mainPS`).
struct VisBufferMergePassData
{
    FullscreenDraw draw{};                 ///< Fullscreen draw.
    VisBufferMergeShaderParams params{};   ///< Shader parameters.
};

/// @brief Adds a compute software rasterizer pass (`MicropolyRaster.hlsl:mainCS`) dispatched indirectly via
///        `culling.swIndirectArgs` at `indirectByteOffset` (`0` for Pass 1, `kSwClusterPass2IndirectByteOffset` for
///        Pass 2 disoccluded SW clusters, `NG-402`). Marked `AsyncCompute` to overlap HW `VisBufferPass*`.
void addSwRasterPass(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle pipeline,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const RDGBufferHandle swClusterIndices,
    const gp::UInt32 indirectByteOffset,
    const RDGBufferHandle swVisBuffer64,
    const gp::StringView passName
) noexcept
{
    const PassResources& passResources = viewData.resources;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;

    SwRasterShaderParams params{};
    rendercore::toGpuColumnMajor(viewData.jitteredViewProj, params.globals.viewProj);
    params.globals.rasterParams[0] = width;
    params.globals.rasterParams[1] = height;
    params.globals.rasterParams[2] = 0u;   // Match `DeferredRenderer` `RasterizerCullMode::None`.
    params.globals.rasterParams[3] = indirectByteOffset / static_cast<gp::UInt32>(sizeof(gp::UInt32));
    // The record is both the dispatch args and the cluster count `mainCS` reads to skip wrapped padding groups.
    params.gSwRasterArgs = builder.createSRV(
        culling.swIndirectArgs,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kSwClusterIndirectArgsUintCount)
    );
    params.gSwVisBuffer64 = builder.createUAV(
        swVisBuffer64, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), width * height)
    );

    const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
    const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
    const bool hasInputs = culling.positions.isValid() && worldFromLocal.isValid() && instanceData.isValid() &&
                           culling.meshlets.isValid() && culling.meshletVertices.isValid() &&
                           culling.meshletTriangles.isValid() && culling.visibleClusters.isValid() &&
                           swClusterIndices.isValid() && culling.meshletCapacity != 0u;
    const bool hasPageStreaming =
        culling.pagePoolBuffer.isValid() && culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid();
    if (hasInputs)
    {
        const gp::rhi::view::ViewDesc rawDesc =
            gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc();
        params.gPositions = builder.createSRV(culling.positions, rawDesc);
        params.gWorldFromLocal = builder.createSRV(
            worldFromLocal,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
        );
        params.gInstanceData = builder.createSRV(
            instanceData,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
        );
        params.gMeshlets = builder.createSRV(
            culling.meshlets,
            makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
        );
        params.gMeshletVertices = builder.createSRV(culling.meshletVertices, rawDesc);
        params.gMeshletTriangles = builder.createSRV(culling.meshletTriangles, rawDesc);
        params.gVisibleClusters = builder.createSRV(
            culling.visibleClusters,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
            )
        );
        params.gSwClusterIndices = builder.createSRV(
            swClusterIndices,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), culling.maxVisibleClusters)
        );
        if (hasPageStreaming)
        {
            params.gGeometryPagePool = builder.createSRV(culling.pagePoolBuffer, rawDesc);
            params.gClusterPageFixups = builder.createSRV(
                culling.clusterPageFixups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
                )
            );
            params.gPageResidencyTable = builder.createSRV(
                culling.pageResidencyTable,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
                )
            );
        }
    }
    const bool canRasterize = viewData.view != nullptr && hasInputs;

    // Frames that cannot rasterize, or run without page streaming, leave those views unbound, as they always were.
    const gp::rdg::RDGNullParameterPolicy nullPolicy =
        hasPageStreaming ? gp::rdg::RDGNullParameterPolicy::Reject : gp::rdg::RDGNullParameterPolicy::Skip;
    static_cast<void>(gp::rdg::addIndirectComputePass(
        builder,
        passName,
        params,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, viewData.settings.shaders.swRasterCS, pipeline },
        gp::rdg::RDGIndirectDispatch{ canRasterize ? culling.swIndirectArgs : RDGBufferHandle{}, indirectByteOffset },
        RDGPassFlags::AsyncCompute,
        nullPolicy
    ));
}

/// @brief Adds a fullscreen-triangle HW + SW Visibility Buffer merge pass (`VisBufferMerge.hlsl:mainPS`) combining
///        `swVisBuffer64` into `visibilityBuffer` and `sceneDepth` via hardware Reverse-Z depth test.
void addVisBufferMergePass(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle pipeline,
    const DeferredViewData& viewData,
    const RDGBufferHandle swVisBuffer64,
    const RDGTextureHandle visibilityBuffer,
    const RDGTextureHandle sceneDepth,
    const gp::StringView passName
) noexcept
{
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;

    VisBufferMergePassData initData{};
    initData.draw.resources = viewData.resources;
    initData.draw.pipeline = (viewData.view != nullptr) ? pipeline : PipelineHandle{};
    initData.draw.pixelShader = viewData.settings.shaders.visBufferMergePS;
    initData.draw.outputWidth = width;
    initData.draw.outputHeight = height;
    initData.params.globals.params[0] = width;
    initData.params.globals.params[1] = height;
    initData.params.gSwVisBuffer64 = builder.createSRV(
        swVisBuffer64, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), width * height)
    );
    const gp::rdg::RDGShaderBindingTable* const bindings =
        (viewData.resources.shaders != nullptr) ? viewData.resources.shaders->getBindingTable(initData.draw.pixelShader)
                                                : nullptr;
    const gp::rdg::RDGNullParameterPolicy nullPolicy = initData.draw.pipeline.isValid()
                                                           ? gp::rdg::RDGNullParameterPolicy::Reject
                                                           : gp::rdg::RDGNullParameterPolicy::Skip;

    static_cast<void>(builder.addPass<VisBufferMergePassData>(
        passName,
        RDGPassFlags::Raster,
        [&initData, visibilityBuffer, sceneDepth, bindings, nullPolicy](
            RDGPassBuilder& passBuilder, VisBufferMergePassData& passData
        ) -> void
    {
        passData = initData;
        static_cast<void>(passBuilder.writeRenderTarget(
            0u, visibilityBuffer, RenderTargetLoadAction::Load, RenderTargetStoreAction::Store
        ));
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        static_cast<void>(passBuilder.declareShaderParameters(initData.params, bindings, nullPolicy));
    },
        [](const RDGPassExecutionContext& ctx, const VisBufferMergePassData& passData) -> void
    {
        recordFullscreenDraw(ctx, passData.draw, passData.params);
    }
    ));
}

/// @brief Submits compacted cluster draws via either `VK_EXT_mesh_shader` (`dispatchIndirectMeshShader`) or the
///        universal vertex-pulling baseline (`multiDrawPrimitiveIndirect` / `vkCmdDrawIndirectCount`).
/// @param[in,out] cmdList Command list inside the pass's render pass.
/// @param[in] indirectArgs Cluster `DrawIndirectParameters`, one `maxClusters` slice per view (null on the mesh path).
/// @param[in] indirectCounts Cluster draw counts.
/// @param[in] viewSlot Slice of `indirectArgs` to draw: 0 for the main view, `1 + c` for DAG shadow cascade `c`.
/// @param[in] countSlot Slot of the draw count in `indirectCounts`.
/// @param[in] maxClusters Argument slots of one slice.
/// @param[in] useMeshShader True for the mesh-shader path (main view only).
void submitClusterDraws(
    gp::rhi::command::CommandList& cmdList,
    gp::rhi::resource::Buffer* const indirectArgs,
    gp::rhi::resource::Buffer* const indirectCounts,
    const gp::UInt32 viewSlot,
    const gp::UInt32 countSlot,
    const gp::UInt32 maxClusters,
    const bool useMeshShader
) noexcept
{
    if (indirectCounts == nullptr || maxClusters == 0u)
    {
        return;
    }
    const gp::UInt32 countOffset = countSlot * static_cast<gp::UInt32>(sizeof(gp::UInt32));
    if (useMeshShader)
    {
        cmdList.dispatchIndirectMeshShader(indirectCounts, countOffset);
        return;
    }
    if (indirectArgs == nullptr)
    {
        return;
    }
    const gp::UInt32 argumentOffset =
        viewSlot * maxClusters * static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
    cmdList.multiDrawPrimitiveIndirect(indirectArgs, argumentOffset, indirectCounts, countOffset, maxClusters);
}

/// @brief Records every visible draw of `view` in a single compacted `drawIndirectCount` MDI call.
/// @details No vertex buffer is bound: the vertex stage pulls from the `GeometryPool` streams, so only the pool's
///          `Index32` buffer feeds the input assembler, with mesh-local indices and a base vertex of 0. `InstanceCull`
///          compacts visible draws into `[viewSlot * indirectViewStride, ...)` and writes the exact visible count into
///          `indirectCounts[viewSlot]`, so every pass issues exactly 1 draw call regardless of scene size.
/// @param[in,out] cmdList Command list inside the pass's render pass.
/// @param[in] view Shaded view.
/// @param[in] indirectArgs Compacted `DrawIndexedIndirectParameters` buffer.
/// @param[in] indirectCounts Per-view `UInt32` visible draw count buffer.
/// @param[in] viewSlot `0` for the main camera view, `1 + c` for shadow cascade `c`.
/// @param[in] countSlot Slot of the visible draw count in `indirectCounts`.
/// @param[in] indirectViewStride Allocated argument slots per view in `indirectArgs`.
void submitSceneDraws(
    gp::rhi::command::CommandList& cmdList,
    const ShadedView& view,
    gp::rhi::resource::Buffer* const indirectArgs,
    gp::rhi::resource::Buffer* const indirectCounts,
    const gp::UInt32 viewSlot,
    const gp::UInt32 countSlot,
    const gp::UInt32 indirectViewStride
) noexcept
{
    const gp::UInt32 drawCount = getSceneDrawCount(view);
    gp::rhi::resource::Buffer* const indexBuffer = view.resources->getGeometryPool().getBuffer(GeometryArena::Index32);
    if (drawCount == 0u || indexBuffer == nullptr || indirectArgs == nullptr || indirectCounts == nullptr)
    {
        return;
    }
    constexpr gp::UInt32 kIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    const gp::UInt32 argumentOffset = viewSlot * indirectViewStride * kIndirectStride;
    const gp::UInt32 countOffset = countSlot * static_cast<gp::UInt32>(sizeof(gp::UInt32));
    cmdList.multiDrawIndexedPrimitiveIndirect(
        indexBuffer, indirectArgs, argumentOffset, indirectCounts, countOffset, drawCount
    );
}

/// @brief Returns whether a scene raster pass draws with every view its shaders need.
/// @param[in] data Pass data of the raster pass.
/// @return True when null members must be rejected instead of skipped.
[[nodiscard]] bool hasEveryRasterView(const GeometryPassData& data) noexcept
{
    const SceneGeometryViews& geometry = data.geometry;
    const bool hasClusterViews = !data.useClusterPath || geometry.isClusterValid();
    const bool hasMeshViews =
        !(data.useClusterPath && data.useMeshShader) || geometry.vertex.gDrawClusterArgs.isValid();
    const bool hasPageViews = !data.isVisBuffer || geometry.vertex.gGeometryPagePool.isValid();
    return data.view != nullptr && data.pipeline.isValid() && geometry.isValid() && hasClusterViews && hasMeshViews &&
           hasPageViews;
}

/// @brief Binds `first`, then optionally `second`, to `shader` by the names its binding table reflects.
/// @tparam InShader RHI shader type (`VertexShader`, `MeshShader`, `PixelShader`).
/// @param[in] ctx Execution context of the pass.
/// @param[in] bindings Binding table of `shader`.
/// @param[in] shader Shader receiving the parameters.
/// @param[in] firstTable Member table of `first`.
/// @param[in] first First parameter struct.
/// @param[in] secondTable Member table of `second`.
/// @param[in] second Second parameter struct, or null.
template <typename InShader>
void bindStageParameters(
    const RDGPassExecutionContext& ctx,
    const gp::rdg::RDGShaderBindingTable& bindings,
    InShader* const shader,
    const gp::rdg::RDGShaderParameterTable firstTable,
    const void* const first,
    const gp::rdg::RDGShaderParameterTable secondTable,
    const void* const second
) noexcept
{
    gp::rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
    static_cast<void>(gp::rdg::bindShaderParameters(ctx.resources, bindings, firstTable, first, batched));
    if (second != nullptr)
    {
        static_cast<void>(gp::rdg::bindShaderParameters(ctx.resources, bindings, secondTable, second, batched));
    }
    ctx.cmdList.setBatchedShaderParameters(shader, batched);
}

/// @brief Records the indirect draws of a scene raster pass with caller-provided vertex-stage constants.
/// @details Binds `constants`, then `data.geometry.vertex` to the vertex (or mesh) shader and
///          `data.geometry.material` to the pixel shader, each by the names that shader reflects. Records nothing when
///          a shader, its binding table, the pipeline or a required view is missing.
/// @param[in] ctx Execution context of the pass.
/// @param[in] data Pass data built at setup.
/// @param[in] constantsTable Member table of the vertex-stage constants struct.
/// @param[in] constants Pointer to the vertex-stage constants struct described by `constantsTable`.
void drawSceneRaster(
    const RDGPassExecutionContext& ctx,
    const GeometryPassData& data,
    const gp::rdg::RDGShaderParameterTable constantsTable,
    const void* const constants
) noexcept
{
    if (data.view == nullptr || data.resources.shaders == nullptr || data.resources.pipelines == nullptr ||
        !data.geometry.isValid() || (data.useClusterPath && !data.geometry.isClusterValid()))
    {
        return;
    }
    const RuntimeShaderRegistry& shaders = *data.resources.shaders;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::PixelShader* const pixelShader =
        shaders.getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    const gp::rdg::RDGShaderBindingTable* const vertexBindings = shaders.getBindingTable(data.vertexShader);
    const gp::rdg::RDGShaderBindingTable* const pixelBindings = shaders.getBindingTable(data.pixelShader);
    if (pipeline == nullptr || pixelShader == nullptr || vertexBindings == nullptr || pixelBindings == nullptr)
    {
        return;
    }
    const bool isMeshPath = data.useClusterPath && data.useMeshShader;
    gp::rhi::shader::MeshShader* const meshShader =
        isMeshPath ? shaders.getShaderAs<gp::rhi::shader::MeshShader>(data.vertexShader) : nullptr;
    gp::rhi::shader::VertexShader* const vertexShader =
        isMeshPath ? nullptr : shaders.getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    const bool hasVertexStage = isMeshPath ? (meshShader != nullptr && data.geometry.vertex.gDrawClusterArgs.isValid())
                                           : vertexShader != nullptr;
    if (!hasVertexStage)
    {
        return;
    }

    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);
    const gp::rdg::RDGShaderParameterTable vertexTable = SceneVertexParams::getShaderParameterTable();
    if (isMeshPath)
    {
        bindStageParameters(
            ctx, *vertexBindings, meshShader, constantsTable, constants, vertexTable, &data.geometry.vertex
        );
    }
    else
    {
        bindStageParameters(
            ctx, *vertexBindings, vertexShader, constantsTable, constants, vertexTable, &data.geometry.vertex
        );
    }
    bindStageParameters(
        ctx,
        *pixelBindings,
        pixelShader,
        SceneMaterialParams::getShaderParameterTable(),
        &data.geometry.material,
        SceneMaterialParams::getShaderParameterTable(),
        nullptr
    );

    gp::rhi::resource::Buffer* const indirectArgs =
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr;
    gp::rhi::resource::Buffer* const indirectCounts =
        data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr;
    if (data.useClusterPath)
    {
        submitClusterDraws(
            cmdList,
            isMeshPath ? nullptr : indirectArgs,
            indirectCounts,
            data.viewSlot,
            data.countSlot,
            data.indirectViewStride,
            isMeshPath
        );
        return;
    }
    submitSceneDraws(
        cmdList, *data.view, indirectArgs, indirectCounts, data.viewSlot, data.countSlot, data.indirectViewStride
    );
}

}   // namespace

void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept
{
    SceneViewConstants constants{};
    rendercore::toGpuColumnMajor(data.viewProjection, constants.globals.viewProj);
    drawSceneRaster(ctx, data, SceneViewConstants::getShaderParameterTable(), &constants);
}

SceneGeometryViews createSceneGeometryViews(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, gp::rhi::pipeline::SamplerState* const materialSampler
) noexcept
{
    SceneGeometryViews views{};
    views.material.gMaterialSampler = materialSampler;
    if (!culling.positions.isValid() || !culling.tangentFrames.isValid() || !culling.uv0.isValid() ||
        !culling.materialTable.isValid())
    {
        return views;
    }
    views.material.gMaterialTable = builder.createSRV(
        culling.materialTable,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
    );

    const GpuSceneBuffer sceneBuffers[3] = { GpuSceneBuffer::WorldFromLocal,
                                             GpuSceneBuffer::PrevWorldFromLocal,
                                             GpuSceneBuffer::InstanceData };
    RDGSRVHandle* const sceneViews[3] = { &views.vertex.gWorldFromLocal,
                                          &views.vertex.gPrevWorldFromLocal,
                                          &views.vertex.gInstanceData };
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        *sceneViews[i] = builder.createSRV(
            culling.getGpuScene(sceneBuffers[i]),
            makeStructuredBufferSRVDesc(GpuScene::getStride(sceneBuffers[i]), culling.gpuSceneCapacity)
        );
    }

    const gp::rhi::view::ViewDesc rawDesc =
        gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc();
    views.vertex.gVertexPositions = builder.createSRV(culling.positions, rawDesc);
    views.vertex.gVertexTangentFrames = builder.createSRV(culling.tangentFrames, rawDesc);
    views.vertex.gVertexUV0 = builder.createSRV(culling.uv0, rawDesc);
    return views;
}

void createClusterGeometryViews(
    gp::rdg::RDGBuilder& builder,
    const CullingData& culling,
    const RDGBufferHandle drawClusterArgsBuffer,
    const bool useMeshShader,
    SceneGeometryViews& views
) noexcept
{
    if (!culling.meshlets.isValid() || !culling.meshletVertices.isValid() || !culling.meshletTriangles.isValid() ||
        !culling.visibleClusters.isValid() || culling.meshletCapacity == 0u)
    {
        return;
    }
    SceneVertexParams& vertex = views.vertex;
    vertex.gMeshlets = builder.createSRV(
        culling.meshlets,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
    );
    const gp::rhi::view::ViewDesc rawDesc =
        gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc();
    vertex.gMeshletVertices = builder.createSRV(culling.meshletVertices, rawDesc);
    vertex.gMeshletTriangles = builder.createSRV(culling.meshletTriangles, rawDesc);
    vertex.gVisibleClusters = builder.createSRV(
        culling.visibleClusters,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
        )
    );
    if (useMeshShader && drawClusterArgsBuffer.isValid())
    {
        vertex.gDrawClusterArgs = builder.createSRV(
            drawClusterArgsBuffer,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters)), culling.maxVisibleClusters
            )
        );
    }
    if (culling.pagePoolBuffer.isValid() && culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid())
    {
        vertex.gGeometryPagePool = builder.createSRV(culling.pagePoolBuffer, rawDesc);
        vertex.gClusterPageFixups = builder.createSRV(
            culling.clusterPageFixups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
            )
        );
        vertex.gPageResidencyTable = builder.createSRV(
            culling.pageResidencyTable,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
            )
        );
    }
}

void declareSceneGeometry(RDGPassBuilder& passBuilder, const GeometryPassData& data) noexcept
{
    const RuntimeShaderRegistry* const shaders = data.resources.shaders;
    const gp::rdg::RDGShaderBindingTable* const vertexBindings =
        (shaders != nullptr) ? shaders->getBindingTable(data.vertexShader) : nullptr;
    const gp::rdg::RDGShaderBindingTable* const pixelBindings =
        (shaders != nullptr) ? shaders->getBindingTable(data.pixelShader) : nullptr;
    const gp::rdg::RDGNullParameterPolicy nullPolicy =
        hasEveryRasterView(data) ? gp::rdg::RDGNullParameterPolicy::Reject : gp::rdg::RDGNullParameterPolicy::Skip;
    static_cast<void>(passBuilder.declareShaderParameters(data.geometry.vertex, vertexBindings, nullPolicy));
    static_cast<void>(passBuilder.declareShaderParameters(data.geometry.material, pixelBindings, nullPolicy));
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addGeometryPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "Geometry");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 fill = viewData.fill;
    const math::Matrix4x4F& jitteredVP = viewData.jitteredViewProj;
    const math::Matrix4x4F& prevUnjitteredVP = viewData.prevUnjitteredViewProj;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const bool useClusterPath =
        settings.enableClusterRasterization && (culling.allInstancesHaveMeshlets || culling.useClusterDag) &&
        (settings.shaders.clusterCullCS.isValid() || culling.useClusterDag) &&
        settings.shaders.clusterGeometryVS.isValid() && settings.shaders.clusterVelocityVS.isValid() &&
        culling.meshlets.isValid() && culling.meshletVertices.isValid() && culling.meshletTriangles.isValid();
    const bool useMeshShader = useClusterPath && viewData.useClusterMeshShaders;
    const bool useVisBuffer = viewData.useVisibilityBuffer &&
                              (shadedView == nullptr || (useClusterPath && settings.shaders.visBufferVS.isValid() &&
                                                         settings.shaders.visBufferPS.isValid()));
    const bool useVisBufferMeshShader = useVisBuffer && useMeshShader && settings.shaders.visBufferMS.isValid() &&
                                        settings.shaders.visBufferMeshPS.isValid();
    const bool retireGBuffer =
        useVisBuffer &&
        (shadedView == nullptr ||
         (gp::rhi::getRHIGlobals().supportsBufferDeviceAddress && settings.shaders.visTileClearCS.isValid() &&
          settings.shaders.visTileClassifyCS.isValid() && settings.shaders.visBufferShadeCS.isValid()));
    const bool useSwRaster = useVisBuffer && useClusterPath && viewData.useSwRaster &&
                             culling.swClusterIndices.isValid() && culling.swIndirectArgs.isValid();

    const RDGBufferHandle mainIndirectArgs = useClusterPath ? culling.clusterIndirectArgs : culling.indirectDrawArgs;
    const RDGBufferHandle mainIndirectCounts =
        useClusterPath ? culling.clusterIndirectCounts : culling.indirectDrawCounts;
    const RDGBufferHandle pass2IndirectArgs =
        useClusterPath ? culling.disoccludedClusterArgs : culling.disoccludedIndirectArgs;
    const gp::UInt32 mainDrawStride = useClusterPath ? culling.maxVisibleClusters : culling.indirectViewStride;
    const gp::UInt32 mainCountSlot = useClusterPath ? kClusterCullCountSlotVisible : 0u;
    const gp::UInt32 pass2CountSlot = useClusterPath ? kClusterCullCountSlotDisoccluded : kDisoccludedCountSlot;

    const gp::rhi::resource::TextureDesc depthDesc =
        TextureCreateDesc::create2D(
            "SceneDepth", static_cast<gp::Int32>(width), static_cast<gp::Int32>(height), gp::rhi::PixelFormat::D32_Float
        )
            .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
            .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthFar);
    const RDGTextureHandle sceneDepth = builder.createTexture("SceneDepth", depthDesc);
    RDGTextureHandle visibilityBuffer{};
    if (useVisBuffer)
    {
        const gp::rhi::resource::TextureDesc visBufferDesc =
            TextureCreateDesc::create2D(
                "VisibilityBuffer", static_cast<gp::Int32>(width), static_cast<gp::Int32>(height), kVisBufferFormat
            )
                .setFlags(kRenderTarget)
                .setClearValue(gp::rhi::resource::ClearValueBinding::kTransparent);
        visibilityBuffer = builder.createTexture("VisibilityBuffer", visBufferDesc);
    }
    RDGBufferHandle swVisBuffer64{};
    if (useSwRaster)
    {
        const gp::UInt32 pixelCount = width * height;
        swVisBuffer64 = builder.createBuffer(
            "SwVisBuffer64",
            gp::rhi::resource::BufferCreateDesc::createStructured(
                "SwVisBuffer64",
                pixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt64)),
                static_cast<gp::UInt32>(sizeof(gp::UInt64))
            )
                .setUsage(kStructuredRW)
        );
    }
    RDGTextureHandle gbufferA{};
    RDGTextureHandle gbufferB{};
    RDGTextureHandle gbufferC{};
    RDGTextureHandle gbufferD{};
    RDGTextureHandle linearDepth{};
    RDGTextureHandle velocityBuffer{};
    if (!retireGBuffer)
    {
        gbufferA = builder.createTexture(
            "GBufferA", makeTargetDesc("GBufferA", width, height, kGBufferFormats[0], kRenderTarget)
        );
        gbufferB = builder.createTexture(
            "GBufferB", makeTargetDesc("GBufferB", width, height, kGBufferFormats[1], kRenderTarget)
        );
        gbufferC = builder.createTexture(
            "GBufferC", makeTargetDesc("GBufferC", width, height, kGBufferFormats[2], kRenderTarget)
        );
        gbufferD = builder.createTexture(
            "GBufferD", makeTargetDesc("GBufferD", width, height, kGBufferFormats[3], kRenderTarget)
        );
        velocityBuffer = builder.createTexture(
            "VelocityBuffer",
            makeTargetDesc("VelocityBuffer", width, height, gp::rhi::PixelFormat::R16G16_Float, kRenderTarget)
        );
    }
    else
    {
        // Demodulated AOVs populated by `VisBufferShade` (RND-904): baseColor, worldNormal, roughnessMetallic,
        // linearDepth, and motionVectors (retiring both the fat 4-MRT `GBuffer` and raster `Velocity` passes).
        gbufferA = builder.createTexture(
            "AovBaseColor",
            makeTargetDesc("AovBaseColor", width, height, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kStorage)
        );
        gbufferB = builder.createTexture(
            "AovWorldNormal",
            makeTargetDesc("AovWorldNormal", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
        );
        gbufferC = builder.createTexture(
            "AovRoughnessMetallic",
            makeTargetDesc("AovRoughnessMetallic", width, height, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kStorage)
        );
        linearDepth = builder.createTexture(
            "AovLinearDepth", makeTargetDesc("AovLinearDepth", width, height, gp::rhi::PixelFormat::R32_Float, kStorage)
        );
        velocityBuffer = builder.createTexture(
            "VelocityBuffer",
            makeTargetDesc("VelocityBuffer", width, height, gp::rhi::PixelFormat::R16G16_Float, kStorage)
        );
    }

    // Every raster pass binds the same scene views; only the cluster views differ by draw arguments.
    const SceneGeometryViews sceneViews = createSceneGeometryViews(builder, culling, renderer.m_materialSampler.get());

    // Wave 1: DepthPrePass (or VisBufferPass1 when `r.Renderer.UseVisBuffer` is enabled).
    GeometryPassData depthPassData{};
    depthPassData.resources = passResources;
    depthPassData.view = shadedView;
    depthPassData.viewProjection = jitteredVP;
    if (useVisBuffer)
    {
        depthPassData.pipeline =
            useVisBufferMeshShader ? renderer.m_meshVisBufferPipelines[fill] : renderer.m_visBufferPipelines[fill];
        depthPassData.vertexShader =
            useVisBufferMeshShader ? settings.shaders.visBufferMS : settings.shaders.visBufferVS;
        depthPassData.pixelShader =
            useVisBufferMeshShader ? settings.shaders.visBufferMeshPS : settings.shaders.visBufferPS;
        depthPassData.useClusterPath = useClusterPath;
        depthPassData.useMeshShader = useVisBufferMeshShader;
        depthPassData.isVisBuffer = true;
    }
    else
    {
        depthPassData.pipeline = useMeshShader ? renderer.m_meshDepthPrePassPipelines[fill]
                                               : (useClusterPath ? renderer.m_clusterDepthPrePassPipelines[fill]
                                                                 : renderer.m_depthPrePassPipelines[fill]);
        depthPassData.vertexShader =
            useMeshShader ? settings.shaders.clusterGeometryMS
                          : (useClusterPath ? settings.shaders.clusterGeometryVS : settings.shaders.depthPrePassVS);
        depthPassData.pixelShader = settings.shaders.depthPrePassPS;
        depthPassData.useClusterPath = useClusterPath;
        depthPassData.useMeshShader = useMeshShader;
        depthPassData.isVisBuffer = false;
    }
    depthPassData.indirectArgs = mainIndirectArgs;
    depthPassData.indirectCounts = mainIndirectCounts;
    depthPassData.viewSlot = 0u;
    depthPassData.countSlot = mainCountSlot;
    depthPassData.indirectViewStride = mainDrawStride;
    depthPassData.width = width;
    depthPassData.height = height;
    const bool depthPass1UseMesh = depthPassData.useMeshShader;
    depthPassData.geometry = sceneViews;
    if (useClusterPath)
    {
        createClusterGeometryViews(builder, culling, mainIndirectArgs, depthPass1UseMesh, depthPassData.geometry);
    }
    static_cast<void>(builder.addPass<GeometryPassData>(
        useVisBuffer ? "VisBufferPass1" : "DepthPrePass",
        RDGPassFlags::Raster,
        [sceneDepth,
         visibilityBuffer,
         mainIndirectArgs,
         mainIndirectCounts,
         depthPass1UseMesh,
         useVisBuffer,
         &depthPassData](RDGPassBuilder& passBuilder, GeometryPassData& passData) -> void
    {
        if (!depthPass1UseMesh)
        {
            static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectArgs));
        }
        static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectCounts));
        if (useVisBuffer)
        {
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, visibilityBuffer, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
        }
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        passData = depthPassData;
        declareSceneGeometry(passBuilder, passData);
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        drawSceneGeometry(ctx, passData);
    }
    ));

    // Two-Pass Hi-Z Occlusion Loop:
    // 1. If SW rasterization is active, clear `SwVisBuffer64`, rasterize Pass 1 SW clusters, and merge into
    //    `VisibilityBuffer` + `SceneDepth` so Pass 1 Hi-Z sees unified HW + SW depth.
    // 2. Build current-frame Pass 1 Hi-Z over unified Pass 1 depth (`BuildHZBPass1`).
    // 3. Re-test Pass-1-occluded instances & clusters against `HZBPass1` (`InstanceCullPass2` -> `ClusterCullPass2`).
    // 4. Draw newly disoccluded HW geometry (`VisBufferPass2`) and SW clusters (`SwRasterPass2` ->
    // `VisBufferMergePass2`).
    if (useSwRaster)
    {
        const gp::UInt32 pixelCount = width * height;
        SwRasterClearShaderParams clearParams{};
        clearParams.globals.rasterParams[0] = width;
        clearParams.globals.rasterParams[1] = height;
        clearParams.gSwVisBuffer64 = builder.createUAV(
            swVisBuffer64, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), pixelCount)
        );
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "SwRasterClear",
            clearParams,
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                       passResources.pipelines,
                                       settings.shaders.swRasterClearCS,
                                       renderer.m_swRasterClearPipeline },
            gp::rdg::RDGGroupCount{
              (shadedView != nullptr) ? getGroupCount(width, 8u) : 0u, getGroupCount(height, 8u), 1u }
        ));

        addSwRasterPass(
            builder,
            renderer.m_swRasterPipeline,
            viewData,
            culling,
            culling.swClusterIndices,
            0u,
            swVisBuffer64,
            "SwRasterPass1"
        );
        addVisBufferMergePass(
            builder,
            renderer.m_visBufferMergePipeline,
            viewData,
            swVisBuffer64,
            visibilityBuffer,
            sceneDepth,
            "VisBufferMergePass1"
        );
    }

    const RDGTextureHandle hzbPass1 =
        addBuildHzbPass(builder, renderer, sceneDepth, "BuildHZBPass1", "HZBPass1", nullptr);
    addInstanceCullPass2(builder, renderer, hzbPass1);
    addClusterCullPass2(builder, renderer, hzbPass1);

    GeometryPassData depthPass2Data = depthPassData;
    if (useVisBuffer)
    {
        depthPass2Data.pipeline = useVisBufferMeshShader ? renderer.m_meshVisBufferLoadPipelines[fill]
                                                         : renderer.m_visBufferLoadPipelines[fill];
    }
    else
    {
        depthPass2Data.pipeline = useMeshShader ? renderer.m_meshDepthPrePassLoadPipelines[fill]
                                                : (useClusterPath ? renderer.m_clusterDepthPrePassLoadPipelines[fill]
                                                                  : renderer.m_depthPrePassLoadPipelines[fill]);
    }
    depthPass2Data.indirectArgs = pass2IndirectArgs;
    depthPass2Data.indirectCounts = mainIndirectCounts;
    depthPass2Data.viewSlot = 0u;
    depthPass2Data.countSlot = pass2CountSlot;
    depthPass2Data.geometry = sceneViews;
    if (useClusterPath)
    {
        createClusterGeometryViews(builder, culling, pass2IndirectArgs, depthPass1UseMesh, depthPass2Data.geometry);
    }
    static_cast<void>(builder.addPass<GeometryPassData>(
        useVisBuffer ? "VisBufferPass2" : "DepthPrePassPass2",
        RDGPassFlags::Raster,
        [sceneDepth,
         visibilityBuffer,
         pass2IndirectArgs,
         mainIndirectCounts,
         depthPass1UseMesh,
         useVisBuffer,
         &depthPass2Data](RDGPassBuilder& passBuilder, GeometryPassData& passData) -> void
    {
        if (!depthPass1UseMesh)
        {
            static_cast<void>(passBuilder.useIndirectArgsBuffer(pass2IndirectArgs));
        }
        static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectCounts));
        if (useVisBuffer)
        {
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, visibilityBuffer, RenderTargetLoadAction::Load, RenderTargetStoreAction::Store
            ));
        }
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        passData = depthPass2Data;
        declareSceneGeometry(passBuilder, passData);
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        drawSceneGeometry(ctx, passData);
    }
    ));

    if (useSwRaster)
    {
        const RDGBufferHandle pass2SwIndices = (culling.useClusterDag && culling.disoccludedSwClusterIndices.isValid())
                                                   ? culling.disoccludedSwClusterIndices
                                                   : culling.swClusterIndices;
        const gp::UInt32 pass2SwArgsOffset = (culling.useClusterDag && culling.disoccludedSwClusterIndices.isValid())
                                                 ? kSwClusterPass2IndirectByteOffset
                                                 : 0u;
        addSwRasterPass(
            builder,
            renderer.m_swRasterPipeline,
            viewData,
            culling,
            pass2SwIndices,
            pass2SwArgsOffset,
            swVisBuffer64,
            "SwRasterPass2"
        );
        addVisBufferMergePass(
            builder,
            renderer.m_visBufferMergePipeline,
            viewData,
            swVisBuffer64,
            visibilityBuffer,
            sceneDepth,
            "VisBufferMergePass2"
        );
    }

    // Wave 2: Legacy GBuffer (retired when Visibility Buffer tile-binned shading is active) + Velocity (depth-equal).
    if (!retireGBuffer)
    {
        GeometryPassData gbufferPassData = depthPassData;
        gbufferPassData.pipeline = useMeshShader ? renderer.m_meshGbufferPipelines[fill]
                                                 : (useClusterPath ? renderer.m_clusterGbufferPipelines[fill]
                                                                   : renderer.m_gbufferPipelines[fill]);
        gbufferPassData.vertexShader =
            useMeshShader ? settings.shaders.clusterGeometryMS
                          : (useClusterPath ? settings.shaders.clusterGeometryVS : settings.shaders.gbufferVS);
        gbufferPassData.pixelShader = settings.shaders.gbufferPS;
        gbufferPassData.useClusterPath = useClusterPath;
        gbufferPassData.useMeshShader = useMeshShader;
        gbufferPassData.isVisBuffer = false;
        gbufferPassData.geometry = sceneViews;
        if (useClusterPath)
        {
            createClusterGeometryViews(builder, culling, mainIndirectArgs, useMeshShader, gbufferPassData.geometry);
        }
        static_cast<void>(builder.addPass<GeometryPassData>(
            "GBuffer",
            RDGPassFlags::Raster,
            [sceneDepth,
             gbufferA,
             gbufferB,
             gbufferC,
             gbufferD,
             mainIndirectArgs,
             mainIndirectCounts,
             useMeshShader,
             &gbufferPassData](RDGPassBuilder& passBuilder, GeometryPassData& passData) -> void
        {
            if (!useMeshShader)
            {
                static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectArgs));
            }
            static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectCounts));
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, gbufferA, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
            static_cast<void>(passBuilder.writeRenderTarget(
                1u, gbufferB, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
            static_cast<void>(passBuilder.writeRenderTarget(
                2u, gbufferC, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
            static_cast<void>(passBuilder.writeRenderTarget(
                3u, gbufferD, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
            static_cast<void>(passBuilder.writeDepthStencil(
                sceneDepth,
                RenderTargetLoadAction::Load,
                RenderTargetStoreAction::Store,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
            ));
            passData = gbufferPassData;
            declareSceneGeometry(passBuilder, passData);
        },
            [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
        {
            drawSceneGeometry(ctx, passData);
        }
        ));
    }

    if (!retireGBuffer)
    {
        VelocityPassData velocityData{};
        VelocityViewGlobals& velocityGlobals = velocityData.constants.globals;
        rendercore::toGpuColumnMajor(jitteredVP, velocityGlobals.jitteredViewProj);
        if (shadedView != nullptr)
        {
            rendercore::toGpuColumnMajor(shadedView->viewProjection, velocityGlobals.currUnjitteredViewProj);
        }
        rendercore::toGpuColumnMajor(prevUnjitteredVP, velocityGlobals.prevUnjitteredViewProj);
        GeometryPassData& velocityDraw = velocityData.draw;
        velocityDraw.resources = passResources;
        velocityDraw.view = shadedView;
        velocityDraw.pipeline = useMeshShader ? renderer.m_meshVelocityPipelines[fill]
                                              : (useClusterPath ? renderer.m_clusterVelocityPipelines[fill]
                                                                : renderer.m_velocityPipelines[fill]);
        velocityDraw.vertexShader =
            useMeshShader ? settings.shaders.clusterVelocityMS
                          : (useClusterPath ? settings.shaders.clusterVelocityVS : settings.shaders.velocityVS);
        velocityDraw.pixelShader = settings.shaders.velocityPS;
        velocityDraw.indirectArgs = mainIndirectArgs;
        velocityDraw.indirectCounts = mainIndirectCounts;
        velocityDraw.countSlot = mainCountSlot;
        velocityDraw.indirectViewStride = mainDrawStride;
        velocityDraw.width = width;
        velocityDraw.height = height;
        velocityDraw.useClusterPath = useClusterPath;
        velocityDraw.useMeshShader = useMeshShader;
        velocityDraw.geometry = sceneViews;
        if (useClusterPath)
        {
            createClusterGeometryViews(builder, culling, mainIndirectArgs, useMeshShader, velocityDraw.geometry);
        }
        static_cast<void>(builder.addPass<VelocityPassData>(
            "Velocity",
            RDGPassFlags::Raster,
            [sceneDepth, velocityBuffer, mainIndirectArgs, mainIndirectCounts, useMeshShader, &velocityData](
                RDGPassBuilder& passBuilder, VelocityPassData& passData
            ) -> void
        {
            if (!useMeshShader)
            {
                static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectArgs));
            }
            static_cast<void>(passBuilder.useIndirectArgsBuffer(mainIndirectCounts));
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, velocityBuffer, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
            static_cast<void>(passBuilder.writeDepthStencil(
                sceneDepth,
                RenderTargetLoadAction::Load,
                RenderTargetStoreAction::Store,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
            ));
            passData = velocityData;
            declareSceneGeometry(passBuilder, passData.draw);
        },
            [](const RDGPassExecutionContext& ctx, const VelocityPassData& passData) -> void
        {
            drawSceneRaster(ctx, passData.draw, VelocityConstants::getShaderParameterTable(), &passData.constants);
        }
        ));
    }

    SceneTextures& sceneTextures = builder.getBlackboard().create<SceneTextures>();
    sceneTextures.sceneDepth = sceneDepth;
    sceneTextures.visibilityBuffer = visibilityBuffer;
    sceneTextures.gbuffers[0] = gbufferA;
    sceneTextures.gbuffers[1] = gbufferB;
    sceneTextures.gbuffers[2] = gbufferC;
    sceneTextures.gbuffers[3] = gbufferD;
    sceneTextures.velocity = velocityBuffer;
    sceneTextures.linearDepth = linearDepth;
}

}   // namespace gp::renderer
