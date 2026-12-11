// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file GeometryPasses.cpp
/// @brief Geometry stage: depth pre-pass, 4-MRT G-buffer, and screen-space velocity, all drawn from the indirect
///        arguments of GPU culling. Publishes `SceneTextures`.
/// @details The G-buffer and velocity passes test depth with `Equal` against the pre-pass (zero overdraw) and only
///          read it, so they overlap the async compute passes that sample depth (`LightCull`, `SSAO`, `BuildHZB`).

#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "device/RHIGlobals.hpp"
#include "memory/Memory.hpp"
#include "pipeline/PipelineEnums.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/MeshShader.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/ShaderParameters.hpp"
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

/// @brief Resource index of `gVertexPositions` in the vertex stages: second descriptor of the set, after `$Globals`.
/// @note Resource indices count descriptors in binding order within a stage's set; they are not binding numbers.
constexpr gp::UInt32 kVertexPositionsIndex = 1u;

/// @brief Resource index of `gMaterialTable` in the pixel stages (binding 1, first descriptor of the pixel set).
constexpr gp::UInt32 kMaterialTableIndex = 0u;

/// @brief Resource index of `gMaterialSampler` in the pixel stages (binding 2, second descriptor of the pixel set).
constexpr gp::UInt32 kMaterialSamplerIndex = 1u;

/// @brief Pass data of the screen-space velocity pass.
struct VelocityPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    VelocityViewGlobals globals{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    RDGBufferHandle indirectCounts{};
    SceneGeometryViews geometry{};
    gp::UInt32 indirectViewStride{ 1u };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    bool useClusterPath{ false };
    bool useMeshShader{ false };
};

/// @brief Pass data of `SwRasterClear` (`MicropolyRaster.hlsl:clearCS`).
struct SwRasterClearPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle swVisBuffer64{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of `SwRasterPass*` (`MicropolyRaster.hlsl:mainCS`).
struct SwRasterPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    SwRasterParams params{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGBufferHandle swIndirectArgs{};
    RDGSRVHandle positions{};
    RDGSRVHandle worldFromLocal{};
    RDGSRVHandle instanceData{};
    RDGSRVHandle meshlets{};
    RDGSRVHandle meshletVertices{};
    RDGSRVHandle meshletTriangles{};
    RDGSRVHandle visibleClusters{};
    RDGSRVHandle swClusterIndices{};
    RDGUAVHandle swVisBuffer64{};
    RDGSRVHandle pagePoolBuffer{};
    RDGSRVHandle clusterPageFixups{};
    RDGSRVHandle pageResidencyTable{};
    RDGSRVHandle swRasterArgs{};
    gp::UInt32 indirectByteOffset{ 0u };
};

/// @brief Pass data of `VisBufferMergePass*` (`Tonemap.hlsl:mainVS` + `VisBufferMerge.hlsl:mainPS`).
struct VisBufferMergePassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    RDGSRVHandle swVisBuffer64{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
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
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 pixelCount = width * height;

    SwRasterPassData initData{};
    initData.resources = passResources;
    initData.view = shadedView;
    gp::memory::copyMemory(initData.params.viewProj, viewData.jitteredViewProj, sizeof(initData.params.viewProj));
    initData.params.rasterParams[0] = width;
    initData.params.rasterParams[1] = height;
    initData.params.rasterParams[2] = 0u;   // Match `DeferredRenderer` `RasterizerCullMode::None`.
    initData.params.rasterParams[3] = indirectByteOffset / static_cast<gp::UInt32>(sizeof(gp::UInt32));
    initData.pipeline = pipeline;
    initData.computeShader = settings.shaders.swRasterCS;
    initData.swIndirectArgs = culling.swIndirectArgs;
    initData.indirectByteOffset = indirectByteOffset;

    static_cast<void>(builder.addPass<SwRasterPassData>(
        passName,
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&culling, swClusterIndices, swVisBuffer64, pixelCount, &initData](
            RDGPassBuilder& passBuilder, SwRasterPassData& passData
        ) -> void
    {
        passData = initData;
        // The record is both the dispatch args and the cluster count `mainCS` reads to skip wrapped padding groups.
        static_cast<void>(
            passBuilder.readBuffer(culling.swIndirectArgs, ResourceAccess::IndirectArgs | ResourceAccess::SRVCompute)
        );
        passData.swRasterArgs = passBuilder.createSRV(
            culling.swIndirectArgs,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kSwClusterIndirectArgsUintCount)
        );
        static_cast<void>(passBuilder.writeBuffer(swVisBuffer64, ResourceAccess::UAVCompute));
        passData.swVisBuffer64 = passBuilder.createUAV(
            swVisBuffer64, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), pixelCount)
        );

        const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
        const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
        if (!culling.positions.isValid() || !worldFromLocal.isValid() || !instanceData.isValid() ||
            !culling.meshlets.isValid() || !culling.meshletVertices.isValid() || !culling.meshletTriangles.isValid() ||
            !culling.visibleClusters.isValid() || !swClusterIndices.isValid() || culling.meshletCapacity == 0u)
        {
            return;
        }

        static_cast<void>(passBuilder.readBuffer(culling.positions, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(worldFromLocal, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(instanceData, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshletVertices, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshletTriangles, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.visibleClusters, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(swClusterIndices, ResourceAccess::SRVCompute));

        const gp::rhi::view::ViewDesc rawDesc =
            gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc();
        passData.positions = passBuilder.createSRV(culling.positions, rawDesc);
        passData.worldFromLocal = passBuilder.createSRV(
            worldFromLocal,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
        );
        passData.instanceData = passBuilder.createSRV(
            instanceData,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
        );
        passData.meshlets = passBuilder.createSRV(
            culling.meshlets,
            makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
        );
        passData.meshletVertices = passBuilder.createSRV(culling.meshletVertices, rawDesc);
        passData.meshletTriangles = passBuilder.createSRV(culling.meshletTriangles, rawDesc);
        passData.visibleClusters = passBuilder.createSRV(
            culling.visibleClusters,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
        );
        passData.swClusterIndices = passBuilder.createSRV(
            swClusterIndices,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), culling.maxVisibleClusters)
        );
        if (culling.pagePoolBuffer.isValid() && culling.clusterPageFixups.isValid() &&
            culling.pageResidencyTable.isValid())
        {
            static_cast<void>(passBuilder.readBuffer(culling.pagePoolBuffer, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.clusterPageFixups, ResourceAccess::SRVCompute));
            static_cast<void>(passBuilder.readBuffer(culling.pageResidencyTable, ResourceAccess::SRVCompute));
            passData.pagePoolBuffer = passBuilder.createSRV(culling.pagePoolBuffer, rawDesc);
            passData.clusterPageFixups = passBuilder.createSRV(
                culling.clusterPageFixups,
                makeStructuredBufferSRVDesc(
                    GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
                )
            );
            passData.pageResidencyTable = passBuilder.createSRV(
                culling.pageResidencyTable,
                makeStructuredBufferSRVDesc(
                    static_cast<gp::UInt32>(sizeof(PageResidencyEntry)), culling.pageResidencyCapacity
                )
            );
        }
    },
        [](const RDGPassExecutionContext& ctx, const SwRasterPassData& passData) -> void
    {
        if (passData.view == nullptr || !passData.positions.isValid() || passData.resources.pipelines == nullptr ||
            passData.resources.shaders == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        gp::rhi::resource::Buffer* const swArgs = ctx.resources.getBuffer(passData.swIndirectArgs);
        if (pipeline == nullptr || shader == nullptr || swArgs == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
        params.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.positions));
        params.setShaderResourceViewParameter(2u, ctx.resources.getSRV(passData.worldFromLocal));
        params.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.instanceData));
        params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.meshlets));
        params.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.meshletVertices));
        params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.meshletTriangles));
        params.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.visibleClusters));
        params.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.swClusterIndices));
        params.setUAVParameter(9u, ctx.resources.getUAV(passData.swVisBuffer64));
        params.setShaderResourceViewParameter(10u, ctx.resources.getSRV(passData.pagePoolBuffer));
        params.setShaderResourceViewParameter(11u, ctx.resources.getSRV(passData.clusterPageFixups));
        params.setShaderResourceViewParameter(12u, ctx.resources.getSRV(passData.pageResidencyTable));
        params.setShaderResourceViewParameter(13u, ctx.resources.getSRV(passData.swRasterArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchIndirectComputeShader(swArgs, passData.indirectByteOffset);
    }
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
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 pixelCount = width * height;

    static_cast<void>(builder.addPass<VisBufferMergePassData>(
        passName,
        RDGPassFlags::Raster,
        [pipeline,
         &passResources,
         &settings,
         shadedView,
         swVisBuffer64,
         visibilityBuffer,
         sceneDepth,
         width,
         height,
         pixelCount](RDGPassBuilder& passBuilder, VisBufferMergePassData& passData) -> void
    {
        static_cast<void>(passBuilder.readBuffer(swVisBuffer64, ResourceAccess::SRVGraphicsPixel));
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
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = pipeline;
        passData.pixelShader = settings.shaders.visBufferMergePS;
        passData.swVisBuffer64 = passBuilder.createSRV(
            swVisBuffer64, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), pixelCount)
        );
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const VisBufferMergePassData& passData) -> void
    {
        if (passData.view == nullptr || passData.resources.pipelines == nullptr ||
            passData.resources.shaders == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
            passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
        gp::rhi::shader::PixelShader* const pixelShader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
        if (pipeline == nullptr || pixelShader == nullptr)
        {
            return;
        }

        VisBufferMergeParams globals{};
        globals.params[0] = passData.width;
        globals.params[1] = passData.height;

        ctx.cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(passData.width), static_cast<gp::Float32>(passData.height), 1.0f
        );
        ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
        gp::rhi::shader::BatchedShaderParameters& pixelParams = ctx.cmdList.getScratchShaderParameters();
        pixelParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        pixelParams.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.swVisBuffer64));
        ctx.cmdList.setBatchedShaderParameters(pixelShader, pixelParams);
        ctx.cmdList.drawPrimitive(0u, 1u, 1u);
    }
    ));
}

/// @brief Sets the cluster vertex/mesh stage resources matching `ClusterGeometry.hlsl`, `ClusterVelocity.hlsl`,
///        and `VisBufferRaster.hlsl`.
void setClusterGeometryParameters(
    gp::rhi::shader::BatchedShaderParameters& params,
    const RDGPassExecutionContext& ctx,
    const SceneGeometryViews& views,
    const bool isVelocity,
    const bool isMeshShader,
    const bool isVisBuffer = false
) noexcept
{
    gp::UInt32 index = kVertexPositionsIndex;
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.positions));
    if (!isVelocity && !isVisBuffer)
    {
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.tangentFrames));
    }
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.uv0));
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.worldFromLocal));
    if (isVelocity)
    {
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.prevWorldFromLocal));
    }
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.instanceData));
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.meshlets));
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.meshletVertices));
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.meshletTriangles));
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.visibleClusters));
    if (isMeshShader)
    {
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.drawClusterArgs));
    }
    if (isVisBuffer)
    {
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.pagePoolBuffer));
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.clusterPageFixups));
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.pageResidencyTable));
    }
}

/// @brief Submits compacted cluster draws via either `VK_EXT_mesh_shader` (`dispatchIndirectMeshShader`) or the
///        universal vertex-pulling baseline (`multiDrawPrimitiveIndirect` / `vkCmdDrawIndirectCount`).
void submitClusterDraws(
    gp::rhi::command::CommandList& cmdList,
    gp::rhi::resource::Buffer* const indirectArgs,
    gp::rhi::resource::Buffer* const indirectCounts,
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
    cmdList.multiDrawPrimitiveIndirect(indirectArgs, 0u, indirectCounts, countOffset, maxClusters);
}

/// @brief Sets the vertex-stage resources of a scene vertex shader: GPU Scene buffers and vertex streams.
/// @details Resource indices follow binding order among the descriptors a stage keeps (`SceneDrawData.hlsli`), so a
///          shader that skips the tangent frames (`Velocity.hlsl`) sees every later buffer one slot earlier, only
///          `Velocity.hlsl` keeps `gPrevWorldFromLocal`, and `gInstanceData` always comes last.
/// @param[in,out] params Vertex-stage parameters.
/// @param[in] ctx Execution context resolving the views.
/// @param[in] views Views of the pass.
/// @param[in] isVelocity True for `Velocity.hlsl` (no tangent frames, previous transforms).
void setSceneGeometryParameters(
    gp::rhi::shader::BatchedShaderParameters& params,
    const RDGPassExecutionContext& ctx,
    const SceneGeometryViews& views,
    const bool isVelocity
) noexcept
{
    gp::UInt32 index = kVertexPositionsIndex;
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.positions));
    if (!isVelocity)
    {
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.tangentFrames));
    }
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.uv0));
    params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.worldFromLocal));
    if (isVelocity)
    {
        params.setShaderResourceViewParameter(index++, ctx.resources.getSRV(views.prevWorldFromLocal));
    }
    params.setShaderResourceViewParameter(index, ctx.resources.getSRV(views.instanceData));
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

/// @brief Records the screen-space velocity draws against the pre-pass depth buffer.
void drawSceneVelocity(const RDGPassExecutionContext& ctx, const VelocityPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || pixelShader == nullptr || !data.geometry.isValid())
    {
        return;
    }

    if (data.useClusterPath && data.useMeshShader)
    {
        gp::rhi::shader::MeshShader* const meshShader =
            data.resources.shaders->getShaderAs<gp::rhi::shader::MeshShader>(data.vertexShader);
        if (meshShader == nullptr || !data.geometry.isClusterValid() || !data.geometry.drawClusterArgs.isValid())
        {
            return;
        }
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
        );
        cmdList.setGraphicsPipelineState(pipeline, 0u, true);

        gp::rhi::shader::BatchedShaderParameters& meshParams = cmdList.getScratchShaderParameters();
        meshParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(data.globals)), &data.globals);
        setClusterGeometryParameters(meshParams, ctx, data.geometry, true, true);
        cmdList.setBatchedShaderParameters(meshShader, meshParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderResourceViewParameter(
            kMaterialTableIndex, ctx.resources.getSRV(data.geometry.materialTable)
        );
        pixelParams.setShaderSampler(kMaterialSamplerIndex, data.sampler);
        cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

        submitClusterDraws(
            cmdList,
            nullptr,
            data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr,
            kClusterCullCountSlotVisible,
            data.indirectViewStride,
            true
        );
        return;
    }

    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    if (vertexShader == nullptr)
    {
        return;
    }
    if (data.useClusterPath && !data.geometry.isClusterValid())
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
    vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(data.globals)), &data.globals);
    if (data.useClusterPath)
    {
        setClusterGeometryParameters(vertexParams, ctx, data.geometry, true, false);
    }
    else
    {
        setSceneGeometryParameters(vertexParams, ctx, data.geometry, true);
    }
    cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

    gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
    pixelParams.setShaderResourceViewParameter(kMaterialTableIndex, ctx.resources.getSRV(data.geometry.materialTable));
    pixelParams.setShaderSampler(kMaterialSamplerIndex, data.sampler);
    cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

    if (data.useClusterPath)
    {
        submitClusterDraws(
            cmdList,
            data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr,
            data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr,
            kClusterCullCountSlotVisible,
            data.indirectViewStride,
            false
        );
        return;
    }

    submitSceneDraws(
        cmdList,
        *data.view,
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr,
        data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr,
        0u,
        0u,
        data.indirectViewStride
    );
}

}   // namespace

void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || pixelShader == nullptr || !data.geometry.isValid())
    {
        return;
    }

    if (data.useClusterPath && data.useMeshShader)
    {
        gp::rhi::shader::MeshShader* const meshShader =
            data.resources.shaders->getShaderAs<gp::rhi::shader::MeshShader>(data.vertexShader);
        if (meshShader == nullptr || !data.geometry.isClusterValid() || !data.geometry.drawClusterArgs.isValid())
        {
            return;
        }
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
        );
        cmdList.setGraphicsPipelineState(pipeline, 0u, true);

        SceneViewGlobals globals{};
        gp::memory::copyMemory(globals.viewProj, data.viewProjection, sizeof(globals.viewProj));
        gp::rhi::shader::BatchedShaderParameters& meshParams = cmdList.getScratchShaderParameters();
        meshParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        setClusterGeometryParameters(meshParams, ctx, data.geometry, false, true, data.isVisBuffer);
        cmdList.setBatchedShaderParameters(meshShader, meshParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderResourceViewParameter(
            kMaterialTableIndex, ctx.resources.getSRV(data.geometry.materialTable)
        );
        pixelParams.setShaderSampler(kMaterialSamplerIndex, data.sampler);
        cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

        submitClusterDraws(
            cmdList,
            nullptr,
            data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr,
            data.countSlot,
            data.indirectViewStride,
            true
        );
        return;
    }

    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    if (vertexShader == nullptr)
    {
        return;
    }
    if (data.useClusterPath && !data.geometry.isClusterValid())
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    SceneViewGlobals globals{};
    gp::memory::copyMemory(globals.viewProj, data.viewProjection, sizeof(globals.viewProj));
    gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
    vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
    if (data.useClusterPath)
    {
        setClusterGeometryParameters(vertexParams, ctx, data.geometry, false, false, data.isVisBuffer);
    }
    else
    {
        setSceneGeometryParameters(vertexParams, ctx, data.geometry, false);
    }
    cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

    gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
    pixelParams.setShaderResourceViewParameter(kMaterialTableIndex, ctx.resources.getSRV(data.geometry.materialTable));
    pixelParams.setShaderSampler(kMaterialSamplerIndex, data.sampler);
    cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

    if (data.useClusterPath)
    {
        submitClusterDraws(
            cmdList,
            data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr,
            data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr,
            data.countSlot,
            data.indirectViewStride,
            false
        );
        return;
    }

    submitSceneDraws(
        cmdList,
        *data.view,
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr,
        data.indirectCounts.isValid() ? ctx.resources.getBuffer(data.indirectCounts) : nullptr,
        data.viewSlot,
        data.countSlot,
        data.indirectViewStride
    );
}

SceneGeometryViews readSceneGeometry(RDGPassBuilder& passBuilder, const CullingData& culling) noexcept
{
    SceneGeometryViews views{};
    if (!culling.positions.isValid() || !culling.tangentFrames.isValid() || !culling.uv0.isValid() ||
        !culling.materialTable.isValid())
    {
        return views;
    }
    static_cast<void>(passBuilder.readBuffer(culling.materialTable, ResourceAccess::SRVGraphicsPixel));
    views.materialTable = passBuilder.createSRV(
        culling.materialTable,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
    );

    const GpuSceneBuffer sceneBuffers[3] = { GpuSceneBuffer::WorldFromLocal,
                                             GpuSceneBuffer::PrevWorldFromLocal,
                                             GpuSceneBuffer::InstanceData };
    RDGSRVHandle* const sceneViews[3] = { &views.worldFromLocal, &views.prevWorldFromLocal, &views.instanceData };
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        const RDGBufferHandle buffer = culling.getGpuScene(sceneBuffers[i]);
        static_cast<void>(passBuilder.readBuffer(buffer, ResourceAccess::SRVGraphicsNonPixel));
        *sceneViews[i] = passBuilder.createSRV(
            buffer, makeStructuredBufferSRVDesc(GpuScene::getStride(sceneBuffers[i]), culling.gpuSceneCapacity)
        );
    }

    const gp::rhi::view::ViewDesc rawDesc =
        gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc();
    const RDGBufferHandle streams[3] = { culling.positions, culling.tangentFrames, culling.uv0 };
    RDGSRVHandle* const outViews[3] = { &views.positions, &views.tangentFrames, &views.uv0 };
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        static_cast<void>(passBuilder.readBuffer(streams[i], ResourceAccess::SRVGraphicsNonPixel));
        *outViews[i] = passBuilder.createSRV(streams[i], rawDesc);
    }
    return views;
}

void readClusterGeometryViews(
    RDGPassBuilder& passBuilder,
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
    static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVGraphicsNonPixel));
    static_cast<void>(passBuilder.readBuffer(culling.meshletVertices, ResourceAccess::SRVGraphicsNonPixel));
    static_cast<void>(passBuilder.readBuffer(culling.meshletTriangles, ResourceAccess::SRVGraphicsNonPixel));
    static_cast<void>(passBuilder.readBuffer(culling.visibleClusters, ResourceAccess::SRVGraphicsNonPixel));

    views.meshlets = passBuilder.createSRV(
        culling.meshlets,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
    );
    const gp::rhi::view::ViewDesc rawDesc =
        gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc();
    views.meshletVertices = passBuilder.createSRV(culling.meshletVertices, rawDesc);
    views.meshletTriangles = passBuilder.createSRV(culling.meshletTriangles, rawDesc);
    views.visibleClusters = passBuilder.createSRV(
        culling.visibleClusters,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(VisibleCluster)), culling.maxVisibleClusters)
    );
    if (useMeshShader && drawClusterArgsBuffer.isValid())
    {
        static_cast<void>(passBuilder.readBuffer(drawClusterArgsBuffer, ResourceAccess::SRVGraphicsNonPixel));
        views.drawClusterArgs = passBuilder.createSRV(
            drawClusterArgsBuffer,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters)), culling.maxVisibleClusters
            )
        );
    }
    if (culling.pagePoolBuffer.isValid() && culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid())
    {
        static_cast<void>(passBuilder.readBuffer(culling.pagePoolBuffer, ResourceAccess::SRVGraphicsNonPixel));
        static_cast<void>(passBuilder.readBuffer(culling.clusterPageFixups, ResourceAccess::SRVGraphicsNonPixel));
        static_cast<void>(passBuilder.readBuffer(culling.pageResidencyTable, ResourceAccess::SRVGraphicsNonPixel));
        views.pagePoolBuffer = passBuilder.createSRV(culling.pagePoolBuffer, rawDesc);
        views.clusterPageFixups = passBuilder.createSRV(
            culling.clusterPageFixups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
            )
        );
        views.pageResidencyTable = passBuilder.createSRV(
            culling.pageResidencyTable,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(PageResidencyEntry)), culling.pageResidencyCapacity
            )
        );
    }
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addGeometryPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 fill = viewData.fill;
    const gp::Float32(&jitteredVP)[16] = viewData.jitteredViewProj;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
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

    // Wave 1: DepthPrePass (or VisBufferPass1 when `r.Renderer.UseVisBuffer` is enabled).
    GeometryPassData depthPassData{};
    depthPassData.resources = passResources;
    depthPassData.view = shadedView;
    gp::memory::copyMemory(depthPassData.viewProjection, jitteredVP, sizeof(depthPassData.viewProjection));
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
    depthPassData.sampler = renderer.m_materialSampler.get();
    depthPassData.indirectArgs = mainIndirectArgs;
    depthPassData.indirectCounts = mainIndirectCounts;
    depthPassData.viewSlot = 0u;
    depthPassData.countSlot = mainCountSlot;
    depthPassData.indirectViewStride = mainDrawStride;
    depthPassData.width = width;
    depthPassData.height = height;
    const bool depthPass1UseMesh = depthPassData.useMeshShader;
    static_cast<void>(builder.addPass<GeometryPassData>(
        useVisBuffer ? "VisBufferPass1" : "DepthPrePass",
        RDGPassFlags::Raster,
        [sceneDepth,
         visibilityBuffer,
         mainIndirectArgs,
         mainIndirectCounts,
         useClusterPath,
         depthPass1UseMesh,
         useVisBuffer,
         &culling,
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
        passData.geometry = readSceneGeometry(passBuilder, culling);
        if (useClusterPath)
        {
            readClusterGeometryViews(passBuilder, culling, mainIndirectArgs, depthPass1UseMesh, passData.geometry);
        }
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneGeometry(ctx, passData);
        }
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
        static_cast<void>(builder.addPass<SwRasterClearPassData>(
            "SwRasterClear",
            RDGPassFlags::Compute,
            [&renderer, &passResources, &settings, shadedView, swVisBuffer64, width, height, pixelCount](
                RDGPassBuilder& passBuilder, SwRasterClearPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(swVisBuffer64, ResourceAccess::UAVCompute));
            passData.resources = passResources;
            passData.view = shadedView;
            passData.pipeline = renderer.m_swRasterClearPipeline;
            passData.computeShader = settings.shaders.swRasterClearCS;
            passData.swVisBuffer64 = passBuilder.createUAV(
                swVisBuffer64, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), pixelCount)
            );
            passData.width = width;
            passData.height = height;
        },
            [](const RDGPassExecutionContext& ctx, const SwRasterClearPassData& passData) -> void
        {
            if (passData.view == nullptr || passData.resources.pipelines == nullptr ||
                passData.resources.shaders == nullptr)
            {
                return;
            }
            gp::rhi::pipeline::ComputePipelineState* const pipeline =
                passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
            gp::rhi::shader::ComputeShader* const shader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
            if (pipeline == nullptr || shader == nullptr)
            {
                return;
            }

            SwRasterParams globals{};
            globals.rasterParams[0] = passData.width;
            globals.rasterParams[1] = passData.height;

            ctx.cmdList.setComputePipelineState(pipeline);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            params.setUAVParameter(1u, ctx.resources.getUAV(passData.swVisBuffer64));
            ctx.cmdList.setBatchedShaderParameters(shader, params);
            ctx.cmdList.dispatchComputeShader((passData.width + 7u) / 8u, (passData.height + 7u) / 8u, 1u);
        }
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
    static_cast<void>(builder.addPass<GeometryPassData>(
        useVisBuffer ? "VisBufferPass2" : "DepthPrePassPass2",
        RDGPassFlags::Raster,
        [sceneDepth,
         visibilityBuffer,
         pass2IndirectArgs,
         mainIndirectCounts,
         useClusterPath,
         depthPass1UseMesh,
         useVisBuffer,
         &culling,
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
        passData.geometry = readSceneGeometry(passBuilder, culling);
        if (useClusterPath)
        {
            readClusterGeometryViews(passBuilder, culling, pass2IndirectArgs, depthPass1UseMesh, passData.geometry);
        }
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneGeometry(ctx, passData);
        }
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
             useClusterPath,
             useMeshShader,
             &culling,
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
            passData.geometry = readSceneGeometry(passBuilder, culling);
            if (useClusterPath)
            {
                readClusterGeometryViews(passBuilder, culling, mainIndirectArgs, useMeshShader, passData.geometry);
            }
        },
            [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
        {
            if (passData.view != nullptr)
            {
                drawSceneGeometry(ctx, passData);
            }
        }
        ));
    }

    if (!retireGBuffer)
    {
        VelocityPassData velocityData{};
        velocityData.resources = passResources;
        velocityData.view = shadedView;
        VelocityViewGlobals& velocityGlobals = velocityData.globals;
        gp::memory::copyMemory(velocityGlobals.jitteredViewProj, jitteredVP, sizeof(velocityGlobals.jitteredViewProj));
        if (shadedView != nullptr)
        {
            gp::memory::copyMemory(
                velocityGlobals.currUnjitteredViewProj,
                shadedView->viewProjection,
                sizeof(velocityGlobals.currUnjitteredViewProj)
            );
        }
        gp::memory::copyMemory(
            velocityGlobals.prevUnjitteredViewProj, prevUnjitteredVP, sizeof(velocityGlobals.prevUnjitteredViewProj)
        );
        velocityData.pipeline = useMeshShader ? renderer.m_meshVelocityPipelines[fill]
                                              : (useClusterPath ? renderer.m_clusterVelocityPipelines[fill]
                                                                : renderer.m_velocityPipelines[fill]);
        velocityData.vertexShader =
            useMeshShader ? settings.shaders.clusterVelocityMS
                          : (useClusterPath ? settings.shaders.clusterVelocityVS : settings.shaders.velocityVS);
        velocityData.pixelShader = settings.shaders.velocityPS;
        velocityData.sampler = renderer.m_materialSampler.get();
        velocityData.indirectArgs = mainIndirectArgs;
        velocityData.indirectCounts = mainIndirectCounts;
        velocityData.indirectViewStride = mainDrawStride;
        velocityData.width = width;
        velocityData.height = height;
        velocityData.useClusterPath = useClusterPath;
        velocityData.useMeshShader = useMeshShader;
        static_cast<void>(builder.addPass<VelocityPassData>(
            "Velocity",
            RDGPassFlags::Raster,
            [sceneDepth,
             velocityBuffer,
             mainIndirectArgs,
             mainIndirectCounts,
             useClusterPath,
             useMeshShader,
             &culling,
             &velocityData](RDGPassBuilder& passBuilder, VelocityPassData& passData) -> void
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
            passData.geometry = readSceneGeometry(passBuilder, culling);
            if (useClusterPath)
            {
                readClusterGeometryViews(passBuilder, culling, mainIndirectArgs, useMeshShader, passData.geometry);
            }
        },
            [](const RDGPassExecutionContext& ctx, const VelocityPassData& passData) -> void
        {
            if (passData.view != nullptr)
            {
                drawSceneVelocity(ctx, passData);
            }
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
