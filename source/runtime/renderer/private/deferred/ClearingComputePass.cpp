// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/ClearingComputePass.hpp"
#include "commands/CommandList.hpp"
#include "maths/vector/Vector4.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"

namespace gp::renderer::deferred
{

void executeClearingComputePass(
    const RDGPassExecutionContext& ctx,
    const gp::rdg::RDGComputeShader& shader,
    const gp::rdg::RDGGroupCount groupCount,
    const gp::rdg::RDGShaderParameterTable table,
    const void* const params,
    const RDGUAVHandle fallbackOutput
) noexcept
{
    const bool canDispatch = !gp::rdg::detail::isEmptyDispatch(groupCount) && shader.pipelines != nullptr &&
                             shader.shaders != nullptr &&
                             shader.pipelines->resolveComputePipeline(shader.pipeline) != nullptr &&
                             shader.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(shader.shader) != nullptr;
    if (!canDispatch)
    {
        ctx.cmdList.clearUAVFloat(
            ctx.resources.getUAV(fallbackOutput), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
        );
        return;
    }
    gp::rdg::detail::executeComputePass(ctx, shader, groupCount, table, params);
}

}   // namespace gp::renderer::deferred
