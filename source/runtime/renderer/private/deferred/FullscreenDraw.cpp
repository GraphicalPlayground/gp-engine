// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/FullscreenDraw.hpp"
#include "commands/CommandList.hpp"
#include "core/RDGTypes.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/RDGShaderParameterBinder.hpp"
#include "shaders/RuntimePSOCache.hpp"         // IWYU pragma: keep
#include "shaders/RuntimeShaderRegistry.hpp"   // IWYU pragma: keep

namespace gp::renderer::deferred
{

void recordFullscreenDraw(
    const gp::rdg::RDGPassExecutionContext& ctx,
    const FullscreenDraw& draw,
    const gp::rdg::RDGShaderParameterTable table,
    const void* const params
) noexcept
{
    if (!draw.pipeline.isValid() || draw.resources.shaders == nullptr || draw.resources.pipelines == nullptr)
    {
        return;
    }
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        draw.resources.pipelines->resolveGraphicsPipeline(draw.pipeline);
    gp::rhi::shader::PixelShader* const pixelShader =
        draw.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(draw.pixelShader);
    const gp::rdg::RDGShaderBindingTable* const bindings = draw.resources.shaders->getBindingTable(draw.pixelShader);
    if (pipeline == nullptr || pixelShader == nullptr || bindings == nullptr)
    {
        return;
    }

    gp::rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
    if (!gp::rdg::bindShaderParameters(ctx.resources, *bindings, table, params, batched))
    {
        return;
    }
    ctx.cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(draw.outputWidth), static_cast<gp::Float32>(draw.outputHeight), 1.0f
    );
    ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
    ctx.cmdList.setBatchedShaderParameters(pixelShader, batched);
    ctx.cmdList.drawPrimitive(0u, 1u, 1u);
}

}   // namespace gp::renderer::deferred
