// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/surfacecache/SurfaceCacheCardPass.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "core/ClearValueBinding.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"                   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourceResolver.hpp"   // IWYU pragma: keep
#include "shaders/PixelShader.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterBinder.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/ShaderParameters.hpp"   // IWYU pragma: keep
#include "shaders/VertexShader.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Most tiles one pass captures (the default budget is 8); the others stay cleared until their next capture.
constexpr gp::UInt32 kMaxCardJobsPerPass = 16u;

/// @brief `$Globals` of `SurfaceCacheCardRaster.hlsl:captureCardVS` (64 bytes).
struct SurfaceCacheCardGlobals
{
    gp::Float32 centerAndHalfDepth[4]{};   ///< `SurfaceCacheCardGpu::worldCenterAndHalfDepth`.
    gp::Float32 axisXAndHalfWidth[4]{};    ///< `SurfaceCacheCardGpu::worldAxisXAndHalfWidth`.
    gp::Float32 axisYAndHalfHeight[4]{};   ///< `SurfaceCacheCardGpu::worldAxisYAndHalfHeight`.
    gp::Float32 captureParams[4]{};        ///< x: material time in seconds.
};

static_assert(sizeof(SurfaceCacheCardGlobals) == 64u, "SurfaceCacheCardGlobals must be 64 bytes.");

/// @brief Vertex-stage constants of one card.
GP_BEGIN_SHADER_PARAMS(SurfaceCacheCardConstants)
GP_CONSTANTS(SurfaceCacheCardGlobals, globals)
GP_END_SHADER_PARAMS()

/// @brief One tile to rasterize.
struct CardDraw
{
    SurfaceCacheCardConstants constants{};   ///< Card projection.
    gp::UInt32 originX{ 0u };                ///< Tile origin in the atlas.
    gp::UInt32 originY{ 0u };                ///< Tile origin in the atlas.
    gp::UInt32 resolution{ 0u };             ///< Tile edge in texels.
    gp::UInt32 firstDrawSlot{ 0u };          ///< First GPU scene slot of the owner.
    gp::UInt32 drawCount{ 0u };              ///< Slots (sections) of the owner.
};

/// @brief Arena payload of the pass.
struct CardPassData
{
    CardDraw draws[kMaxCardJobsPerPass]{};   ///< Tiles.
    gp::UInt32 count{ 0u };                  ///< Tiles used.
    SceneGeometryViews geometry{};           ///< Scene views of both stages.
    PassResources resources{};               ///< Shader registry and PSO cache.
    const ShadedView* view{ nullptr };       ///< Frame view: GPU scene and geometry pool.
    ShaderAssetHandle vertexShader{};        ///< Vertex shader.
    ShaderAssetHandle pixelShader{};         ///< Pixel shader.
    PipelineHandle pipeline{};               ///< Pipeline of the two.
};

/// @brief Records every tile.
/// @param[in] ctx Execution context of the pass.
/// @param[in] data Pass data built at setup.
void drawCards(const RDGPassExecutionContext& ctx, const CardPassData& data) noexcept
{
    const RuntimeShaderRegistry& shaders = *data.resources.shaders;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::VertexShader* const vertexShader =
        shaders.getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    gp::rhi::shader::PixelShader* const pixelShader =
        shaders.getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    const gp::rdg::RDGShaderBindingTable* const vertexBindings = shaders.getBindingTable(data.vertexShader);
    const gp::rdg::RDGShaderBindingTable* const pixelBindings = shaders.getBindingTable(data.pixelShader);
    gp::rhi::resource::Buffer* const indexBuffer =
        data.view->resources->getGeometryPool().getBuffer(GeometryArena::Index32);
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr || vertexBindings == nullptr ||
        pixelBindings == nullptr || indexBuffer == nullptr)
    {
        return;
    }

    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    const GpuScene& gpuScene = *data.view->gpuScene;
    for (gp::UInt32 i = 0u; i < data.count; ++i)
    {
        const CardDraw& card = data.draws[i];
        cmdList.setViewport(
            static_cast<gp::Float32>(card.originX),
            static_cast<gp::Float32>(card.originY),
            0.0f,
            static_cast<gp::Float32>(card.originX + card.resolution),
            static_cast<gp::Float32>(card.originY + card.resolution),
            1.0f
        );
        cmdList.setGraphicsPipelineState(pipeline, 0u, true);

        gp::rhi::shader::BatchedShaderParameters& vertexBatch = cmdList.getScratchShaderParameters();
        static_cast<void>(gp::rdg::bindShaderParameters(
            ctx.resources,
            *vertexBindings,
            SurfaceCacheCardConstants::getShaderParameterTable(),
            &card.constants,
            vertexBatch
        ));
        static_cast<void>(gp::rdg::bindShaderParameters(
            ctx.resources,
            *vertexBindings,
            SceneVertexParams::getShaderParameterTable(),
            &data.geometry.vertex,
            vertexBatch
        ));
        cmdList.setBatchedShaderParameters(vertexShader, vertexBatch);

        gp::rhi::shader::BatchedShaderParameters& pixelBatch = cmdList.getScratchShaderParameters();
        static_cast<void>(gp::rdg::bindShaderParameters(
            ctx.resources,
            *pixelBindings,
            SceneMaterialParams::getShaderParameterTable(),
            &data.geometry.material,
            pixelBatch
        ));
        cmdList.setBatchedShaderParameters(pixelShader, pixelBatch);

        const gp::UInt32 slotEnd = gp::math::min(card.firstDrawSlot + card.drawCount, gpuScene.getInstanceCount());
        for (gp::UInt32 slot = card.firstDrawSlot; slot < slotEnd; ++slot)
        {
            // The CPU mirror and the uploaded instance hold the same LOD, so indices and vertex offsets match.
            const GpuSceneInstanceData& instance = gpuScene.getInstance(slot).instanceData;
            if (instance.indexCount != 0u)
            {
                cmdList.drawIndexedPrimitive(
                    indexBuffer, 0, slot, 0u, instance.firstIndex, instance.indexCount / 3u, 1u
                );
            }
        }
    }
}

}   // namespace

void addSurfaceCacheCardPass(
    gp::rdg::RDGBuilder& builder,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const SurfaceCacheCardPassInputs& inputs
) noexcept
{
    CardPassData pass{};
    pass.resources = viewData.resources;
    pass.view = viewData.view;
    pass.vertexShader = inputs.vertexShader;
    pass.pixelShader = inputs.pixelShader;
    pass.pipeline = inputs.pipeline;
    if (pass.view == nullptr || pass.view->gpuScene == nullptr || pass.view->resources == nullptr ||
        pass.resources.shaders == nullptr || pass.resources.pipelines == nullptr || !pass.pipeline.isValid())
    {
        return;
    }
    pass.geometry = createSceneGeometryViews(builder, culling, inputs.materialSampler);
    if (!pass.geometry.isValid())
    {
        return;
    }

    for (const SurfaceCacheCaptureJob& job: inputs.jobs)
    {
        if (pass.count == kMaxCardJobsPerPass || job.cardId >= inputs.cards.size())
        {
            break;
        }
        for (const GiInstanceRecord& instance: inputs.instances)
        {
            if (instance.handle.index != job.instanceKey)
            {
                continue;
            }
            const SurfaceCacheCardGpu& card = inputs.cards[job.cardId];
            CardDraw& draw = pass.draws[pass.count++];
            SurfaceCacheCardGlobals& globals = draw.constants.globals;
            gp::memory::copyMemory(
                globals.centerAndHalfDepth, card.worldCenterAndHalfDepth, sizeof(globals.centerAndHalfDepth)
            );
            gp::memory::copyMemory(
                globals.axisXAndHalfWidth, card.worldAxisXAndHalfWidth, sizeof(globals.axisXAndHalfWidth)
            );
            gp::memory::copyMemory(
                globals.axisYAndHalfHeight, card.worldAxisYAndHalfHeight, sizeof(globals.axisYAndHalfHeight)
            );
            globals.captureParams[0] = pass.view->timeSeconds;
            draw.originX = job.pageOriginX;
            draw.originY = job.pageOriginY;
            draw.resolution = job.resolution;
            draw.firstDrawSlot = instance.firstDrawSlot;
            draw.drawCount = instance.drawCount;
            break;
        }
    }
    if (pass.count == 0u)
    {
        return;
    }

    const RDGTextureHandle depth = builder.createTexture(
        "SurfaceCacheCardDepth",
        gp::rhi::resource::TextureCreateDesc::create2D(
            "SurfaceCacheCardDepth",
            static_cast<gp::Int32>(inputs.atlasWidth),
            static_cast<gp::Int32>(inputs.atlasHeight),
            gp::rhi::PixelFormat::D32_Float
        )
            .setFlags(TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthFar)
    );
    static_cast<void>(builder.addPass<CardPassData>(
        "SurfaceCacheCardRaster",
        RDGPassFlags::Raster,
        [&pass, &inputs, depth](RDGPassBuilder& passBuilder, CardPassData& passData) -> void
    {
        for (gp::UInt32 i = 0u; i < kSurfaceCacheCardTargetCount; ++i)
        {
            static_cast<void>(passBuilder.writeRenderTarget(
                i, inputs.targets[i], RenderTargetLoadAction::Load, RenderTargetStoreAction::Store
            ));
        }
        static_cast<void>(passBuilder.writeDepthStencil(
            depth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::NoAction,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        passData = pass;
        static_cast<void>(passBuilder.declareShaderParameters(
            pass.geometry.vertex,
            pass.resources.shaders->getBindingTable(pass.vertexShader),
            gp::rdg::RDGNullParameterPolicy::Reject
        ));
        static_cast<void>(passBuilder.declareShaderParameters(
            pass.geometry.material,
            pass.resources.shaders->getBindingTable(pass.pixelShader),
            gp::rdg::RDGNullParameterPolicy::Reject
        ));
    },
        [](const RDGPassExecutionContext& ctx, const CardPassData& passData) -> void
    {
        drawCards(ctx, passData);
    }
    ));
}

}   // namespace gp::renderer::deferred
