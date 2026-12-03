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
struct SceneDrawGlobals
{
    gp::Float32 mvp[16];
    gp::Float32 model[16];
    gp::Float32 baseColorFactor[4];
    gp::Float32 materialParams[4];
    gp::Float32 emissiveOcclusion[4];
};

/// @brief `$Globals` of `Velocity.hlsl`.
struct VelocityDrawGlobals
{
    gp::Float32 jitteredMVP[16];
    gp::Float32 currUnjitteredMVP[16];
    gp::Float32 prevUnjitteredMVP[16];
    gp::Float32 alphaParams[4];
};

/// @brief Pass data of the screen-space velocity pass.
struct VelocityPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 jitteredViewProj[16]{};
    gp::Float32 currUnjitteredViewProj[16]{};
    gp::Float32 prevUnjitteredViewProj[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Records per-object screen-space velocity draws against the pre-pass depth buffer.
void drawSceneVelocity(const RDGPassExecutionContext& ctx, const VelocityPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr)
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    gp::rhi::resource::Buffer* const indirectArgsBuffer =
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr;
    constexpr gp::UInt32 kIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));

    for (gp::USize drawIndex = 0u; drawIndex < data.view->draws.size(); ++drawIndex)
    {
        const SceneMeshDraw& draw = data.view->draws[drawIndex];
        VelocityDrawGlobals globals{};
        multiplyColumnMajor(data.jitteredViewProj, draw.worldTransform, globals.jitteredMVP);
        multiplyColumnMajor(data.currUnjitteredViewProj, draw.worldTransform, globals.currUnjitteredMVP);
        if (draw.hasPrevWorldTransform)
        {
            multiplyColumnMajor(data.prevUnjitteredViewProj, draw.prevWorldTransform, globals.prevUnjitteredMVP);
        }
        else
        {
            multiplyColumnMajor(data.prevUnjitteredViewProj, draw.worldTransform, globals.prevUnjitteredMVP);
        }
        globals.alphaParams[0] = draw.baseColorFactor[3];
        globals.alphaParams[1] = draw.alphaCutoff;

        gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
        vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderTexture(0u, draw.baseColorTexture);
        pixelParams.setShaderSampler(1u, data.sampler);
        cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

        cmdList.setStreamSource(0u, draw.vertexBuffer, 0u);
        if (indirectArgsBuffer != nullptr && drawIndex < DeferredRenderer::kMaxCulledDraws)
        {
            const gp::UInt32 argOffset = static_cast<gp::UInt32>(drawIndex) * kIndirectStride;
            cmdList.drawIndexedPrimitiveIndirect(draw.indexBuffer, indirectArgsBuffer, argOffset);
        }
        else
        {
            cmdList.drawIndexedPrimitive(draw.indexBuffer, 0, 0u, draw.vertexCount, 0u, draw.indexCount / 3u, 1u);
        }
    }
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
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr)
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    gp::rhi::resource::Buffer* const indirectArgsBuffer =
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr;
    constexpr gp::UInt32 kIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));

    for (gp::USize drawIndex = 0u; drawIndex < data.view->draws.size(); ++drawIndex)
    {
        const SceneMeshDraw& draw = data.view->draws[drawIndex];
        SceneDrawGlobals globals{};
        multiplyColumnMajor(data.viewProjection, draw.worldTransform, globals.mvp);
        std::memcpy(globals.model, draw.worldTransform, sizeof(globals.model));
        std::memcpy(globals.baseColorFactor, draw.baseColorFactor, sizeof(globals.baseColorFactor));
        globals.materialParams[0] = draw.metallicFactor;
        globals.materialParams[1] = draw.roughnessFactor;
        globals.materialParams[2] = draw.alphaCutoff;
        globals.materialParams[3] = draw.normalScale;
        globals.emissiveOcclusion[0] = draw.emissiveFactor[0];
        globals.emissiveOcclusion[1] = draw.emissiveFactor[1];
        globals.emissiveOcclusion[2] = draw.emissiveFactor[2];
        globals.emissiveOcclusion[3] = draw.occlusionStrength;

        gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
        vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderTexture(0u, draw.baseColorTexture);
        pixelParams.setShaderSampler(1u, data.sampler);
        if (data.bindsMetallicRoughness)
        {
            pixelParams.setShaderTexture(2u, draw.metallicRoughnessTexture);
            pixelParams.setShaderTexture(3u, draw.normalTexture);
            pixelParams.setShaderTexture(4u, draw.occlusionTexture);
            pixelParams.setShaderTexture(5u, draw.emissiveTexture);
        }
        cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

        cmdList.setStreamSource(0u, draw.vertexBuffer, 0u);
        if (indirectArgsBuffer != nullptr && drawIndex < DeferredRenderer::kMaxCulledDraws)
        {
            const gp::UInt32 argOffset = (data.indirectBaseSlot + static_cast<gp::UInt32>(drawIndex)) * kIndirectStride;
            cmdList.drawIndexedPrimitiveIndirect(draw.indexBuffer, indirectArgsBuffer, argOffset);
        }
        else
        {
            cmdList.drawIndexedPrimitive(draw.indexBuffer, 0, 0u, draw.vertexCount, 0u, draw.indexCount / 3u, 1u);
        }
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
    const SceneRenderView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 fill = viewData.fill;
    const gp::Float32(&jitteredVP)[16] = viewData.jitteredViewProj;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
    const RDGBufferHandle indirectDrawArgs = builder.getBlackboard().get<CullingData>().indirectDrawArgs;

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
        [sceneDepth, indirectDrawArgs, &depthPassData](RDGPassBuilder& passBuilder, GeometryPassData& passData) -> void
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
    gbufferPassData.bindsMetallicRoughness = true;
    static_cast<void>(builder.addPass<GeometryPassData>(
        "GBuffer",
        RDGPassFlags::Raster,
        [sceneDepth, gbufferA, gbufferB, gbufferC, gbufferD, indirectDrawArgs, &gbufferPassData](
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
    std::memcpy(velocityData.jitteredViewProj, jitteredVP, sizeof(velocityData.jitteredViewProj));
    if (shadedView != nullptr)
    {
        std::memcpy(
            velocityData.currUnjitteredViewProj, shadedView->viewProjection, sizeof(velocityData.currUnjitteredViewProj)
        );
    }
    std::memcpy(velocityData.prevUnjitteredViewProj, prevUnjitteredVP, sizeof(velocityData.prevUnjitteredViewProj));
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
        [sceneDepth, velocityBuffer, indirectDrawArgs, &velocityData](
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
