// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file GeometryPasses.cpp
/// @brief Geometry stage: depth pre-pass, 4-MRT G-buffer, and screen-space velocity, all drawn from the indirect
///        arguments of GPU culling. Publishes `SceneTextures`.
/// @details The G-buffer and velocity passes test depth with `Equal` against the pre-pass (zero overdraw) and only
///          read it, so they overlap the async compute passes that sample depth (`LightCull`, `SSAO`, `BuildHZB`).

#include "commands/CommandList.hpp"
#include "core/ClearValueBinding.hpp"
#include "DeferredRendererInternal.hpp"
#include "pipeline/PipelineEnums.hpp"   // IWYU pragma: keep
#include "RDGBuilder.hpp"
#include "RDGResourceResolver.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"
#include <cstring>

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

/// @brief Resource index of `gDrawData` in the vertex stages: second descriptor of the set, after `$Globals`.
/// @note Resource indices count descriptors in binding order within a stage's set; they are not binding numbers.
constexpr gp::UInt32 kDrawDataIndex = 1u;

/// @brief Resource index of `gMaterialSampler` in the pixel stages, the only descriptor of their set (binding 2).
constexpr gp::UInt32 kMaterialSamplerIndex = 0u;

/// @brief Pass data of the screen-space velocity pass.
struct VelocityPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    VelocityViewGlobals globals{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    RDGSRVHandle drawData{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Records every draw of `view` against the bound pipeline.
/// @details When all draws share one vertex and one index buffer, the culled draws go out as a single multi-draw
///          indirect call; otherwise each takes its own indirect record. Draws past `kMaxCulledDraws` are not culled
///          and draw directly. In every path the draw's first instance is its draw index, which the vertex stage reads
///          back as `BaseInstance` to fetch its `SceneDrawData`.
/// @param[in,out] cmdList Command list inside the pass's render pass.
/// @param[in] view Shaded view.
/// @param[in] indirectArgs Culled `DrawIndexedIndirectParameters`; null draws everything directly.
/// @param[in] indirectBaseSlot First record of this pass's view in `indirectArgs`.
void submitSceneDraws(
    gp::rhi::command::CommandList& cmdList,
    const SceneRenderView& view,
    gp::rhi::resource::Buffer* const indirectArgs,
    const gp::UInt32 indirectBaseSlot
) noexcept
{
    const gp::UInt32 drawCount = getSceneDrawCount(view);
    if (drawCount == 0u)
    {
        return;
    }
    constexpr gp::UInt32 kIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    const gp::UInt32 culledCount = (indirectArgs == nullptr) ? 0u
                                   : (drawCount < DeferredRenderer::kMaxCulledDraws)
                                       ? drawCount
                                       : DeferredRenderer::kMaxCulledDraws;

    const SceneMeshDraw& firstDraw = view.draws[0];
    bool sharesGeometry = true;
    for (gp::UInt32 drawIndex = 1u; drawIndex < drawCount && sharesGeometry; ++drawIndex)
    {
        const SceneMeshDraw& draw = view.draws[drawIndex];
        sharesGeometry = (draw.vertexBuffer == firstDraw.vertexBuffer) && (draw.indexBuffer == firstDraw.indexBuffer);
    }

    gp::UInt32 nextDraw = 0u;
    if (sharesGeometry)
    {
        cmdList.setStreamSource(0u, firstDraw.vertexBuffer, 0u);
        if (culledCount > 0u)
        {
            cmdList.multiDrawIndexedPrimitiveIndirect(
                firstDraw.indexBuffer, indirectArgs, indirectBaseSlot * kIndirectStride, nullptr, 0u, culledCount
            );
            nextDraw = culledCount;
        }
    }
    for (gp::UInt32 drawIndex = nextDraw; drawIndex < drawCount; ++drawIndex)
    {
        const SceneMeshDraw& draw = view.draws[drawIndex];
        if (!sharesGeometry)
        {
            cmdList.setStreamSource(0u, draw.vertexBuffer, 0u);
        }
        if (drawIndex < culledCount)
        {
            cmdList.drawIndexedPrimitiveIndirect(
                draw.indexBuffer, indirectArgs, (indirectBaseSlot + drawIndex) * kIndirectStride
            );
        }
        else
        {
            cmdList.drawIndexedPrimitive(
                draw.indexBuffer,
                draw.baseVertex,
                drawIndex,
                draw.vertexCount,
                draw.firstIndex,
                draw.indexCount / 3u,
                1u
            );
        }
    }
}

/// @brief Records the screen-space velocity draws against the pre-pass depth buffer.
void drawSceneVelocity(const RDGPassExecutionContext& ctx, const VelocityPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr || !data.drawData.isValid())
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
    vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(data.globals)), &data.globals);
    vertexParams.setShaderResourceViewParameter(kDrawDataIndex, ctx.resources.getSRV(data.drawData));
    cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

    gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
    pixelParams.setShaderSampler(kMaterialSamplerIndex, data.sampler);
    cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

    submitSceneDraws(
        cmdList, *data.view, data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr, 0u
    );
}

}   // namespace

void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr || !data.drawData.isValid())
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    SceneViewGlobals globals{};
    std::memcpy(globals.viewProj, data.viewProjection, sizeof(globals.viewProj));
    gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
    vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
    vertexParams.setShaderResourceViewParameter(kDrawDataIndex, ctx.resources.getSRV(data.drawData));
    cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

    gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
    pixelParams.setShaderSampler(kMaterialSamplerIndex, data.sampler);
    cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

    submitSceneDraws(
        cmdList,
        *data.view,
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr,
        data.indirectBaseSlot
    );
}

RDGSRVHandle readSceneDrawData(RDGPassBuilder& passBuilder, const RDGBufferHandle drawData) noexcept
{
    if (!drawData.isValid())
    {
        return RDGSRVHandle{};
    }
    static_cast<void>(passBuilder.readBuffer(drawData, ResourceAccess::SRVGraphicsNonPixel));
    return passBuilder.createSRV(
        drawData, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(SceneDrawData)), kMaxSceneDraws)
    );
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
    const SceneRenderView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 fill = viewData.fill;
    const gp::Float32(&jitteredVP)[16] = viewData.jitteredViewProj;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const RDGBufferHandle indirectDrawArgs = culling.indirectDrawArgs;
    const RDGBufferHandle drawData = culling.drawData;

    const gp::rhi::resource::TextureDesc depthDesc =
        TextureCreateDesc::create2D(
            "SceneDepth", static_cast<gp::Int32>(width), static_cast<gp::Int32>(height), gp::rhi::PixelFormat::D32_Float
        )
            .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
            .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthOne);
    const RDGTextureHandle sceneDepth = builder.createTexture("SceneDepth", depthDesc);
    const RDGTextureHandle gbufferA =
        builder.createTexture("GBufferA", makeTargetDesc("GBufferA", width, height, kGBufferFormats[0], kRenderTarget));
    const RDGTextureHandle gbufferB =
        builder.createTexture("GBufferB", makeTargetDesc("GBufferB", width, height, kGBufferFormats[1], kRenderTarget));
    const RDGTextureHandle gbufferC =
        builder.createTexture("GBufferC", makeTargetDesc("GBufferC", width, height, kGBufferFormats[2], kRenderTarget));
    const RDGTextureHandle gbufferD =
        builder.createTexture("GBufferD", makeTargetDesc("GBufferD", width, height, kGBufferFormats[3], kRenderTarget));
    const RDGTextureHandle velocityBuffer = builder.createTexture(
        "VelocityBuffer",
        makeTargetDesc("VelocityBuffer", width, height, gp::rhi::PixelFormat::R16G16_Float, kRenderTarget)
    );

    // Wave 1: DepthPrePass (indirect).
    GeometryPassData depthPassData{};
    depthPassData.resources = passResources;
    depthPassData.view = shadedView;
    std::memcpy(depthPassData.viewProjection, jitteredVP, sizeof(depthPassData.viewProjection));
    depthPassData.pipeline = renderer.m_depthPrePassPipelines[fill];
    depthPassData.vertexShader = settings.shaders.depthPrePassVS;
    depthPassData.pixelShader = settings.shaders.depthPrePassPS;
    depthPassData.sampler = renderer.m_materialSampler.get();
    depthPassData.indirectArgs = indirectDrawArgs;
    depthPassData.indirectBaseSlot = 0u;
    depthPassData.width = width;
    depthPassData.height = height;
    static_cast<void>(builder.addPass<GeometryPassData>(
        "DepthPrePass",
        RDGPassFlags::Raster,
        [sceneDepth, indirectDrawArgs, drawData, &depthPassData](
            RDGPassBuilder& passBuilder, GeometryPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        passData = depthPassData;
        passData.drawData = readSceneDrawData(passBuilder, drawData);
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneGeometry(ctx, passData);
        }
    }
    ));

    // Wave 2: GBuffer + Velocity (raster, depth-equal).
    GeometryPassData gbufferPassData = depthPassData;
    gbufferPassData.pipeline = renderer.m_gbufferPipelines[fill];
    gbufferPassData.vertexShader = settings.shaders.gbufferVS;
    gbufferPassData.pixelShader = settings.shaders.gbufferPS;
    static_cast<void>(builder.addPass<GeometryPassData>(
        "GBuffer",
        RDGPassFlags::Raster,
        [sceneDepth, gbufferA, gbufferB, gbufferC, gbufferD, indirectDrawArgs, drawData, &gbufferPassData](
            RDGPassBuilder& passBuilder, GeometryPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
        static_cast<void>(
            passBuilder.writeRenderTarget(0u, gbufferA, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(1u, gbufferB, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(2u, gbufferC, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(3u, gbufferD, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
        ));
        passData = gbufferPassData;
        passData.drawData = readSceneDrawData(passBuilder, drawData);
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneGeometry(ctx, passData);
        }
    }
    ));

    VelocityPassData velocityData{};
    velocityData.resources = passResources;
    velocityData.view = shadedView;
    VelocityViewGlobals& velocityGlobals = velocityData.globals;
    std::memcpy(velocityGlobals.jitteredViewProj, jitteredVP, sizeof(velocityGlobals.jitteredViewProj));
    if (shadedView != nullptr)
    {
        std::memcpy(
            velocityGlobals.currUnjitteredViewProj,
            shadedView->viewProjection,
            sizeof(velocityGlobals.currUnjitteredViewProj)
        );
    }
    std::memcpy(
        velocityGlobals.prevUnjitteredViewProj, prevUnjitteredVP, sizeof(velocityGlobals.prevUnjitteredViewProj)
    );
    velocityData.pipeline = renderer.m_velocityPipelines[fill];
    velocityData.vertexShader = settings.shaders.velocityVS;
    velocityData.pixelShader = settings.shaders.velocityPS;
    velocityData.sampler = renderer.m_materialSampler.get();
    velocityData.indirectArgs = indirectDrawArgs;
    velocityData.width = width;
    velocityData.height = height;
    static_cast<void>(builder.addPass<VelocityPassData>(
        "Velocity",
        RDGPassFlags::Raster,
        [sceneDepth, velocityBuffer, indirectDrawArgs, drawData, &velocityData](
            RDGPassBuilder& passBuilder, VelocityPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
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
        passData.drawData = readSceneDrawData(passBuilder, drawData);
    },
        [](const RDGPassExecutionContext& ctx, const VelocityPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneVelocity(ctx, passData);
        }
    }
    ));

    SceneTextures& sceneTextures = builder.getBlackboard().create<SceneTextures>();
    sceneTextures.sceneDepth = sceneDepth;
    sceneTextures.gbuffers[0] = gbufferA;
    sceneTextures.gbuffers[1] = gbufferB;
    sceneTextures.gbuffers[2] = gbufferC;
    sceneTextures.gbuffers[3] = gbufferD;
    sceneTextures.velocity = velocityBuffer;
}

}   // namespace gp::renderer
