// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "dispatch/RDGComputePass.hpp"
#include "commands/CommandList.hpp"
#include "core/RDGTypes.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/RDGShaderParameterBinder.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shaders/ShaderParameters.hpp"

namespace gp::rdg::detail
{

const RDGShaderBindingTable* findComputeBindings(const RDGComputeShader& shader) noexcept
{
    return (shader.shaders != nullptr) ? shader.shaders->getBindingTable(shader.shader) : nullptr;
}

void executeComputePass(
    const RDGPassExecutionContext& ctx,
    const RDGComputeShader& shader,
    const RDGGroupCount groupCount,
    const RDGShaderParameterTable table,
    const void* const params
) noexcept
{
    if (isEmptyDispatch(groupCount))
    {
        return;
    }
    rhi::pipeline::ComputePipelineState* const pipeline =
        (shader.pipelines != nullptr) ? shader.pipelines->resolveComputePipeline(shader.pipeline) : nullptr;
    rhi::shader::ComputeShader* const computeShader =
        (shader.shaders != nullptr) ? shader.shaders->getShaderAs<rhi::shader::ComputeShader>(shader.shader) : nullptr;
    const RDGShaderBindingTable* const bindings =
        (shader.shaders != nullptr) ? shader.shaders->getBindingTable(shader.shader) : nullptr;
    if (pipeline == nullptr || computeShader == nullptr || bindings == nullptr)
    {
        return;
    }

    ctx.cmdList.setComputePipelineState(pipeline);
    rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
    static_cast<void>(bindShaderParameters(ctx.resources, *bindings, table, params, batched));
    ctx.cmdList.setBatchedShaderParameters(computeShader, batched);
    ctx.cmdList.dispatchComputeShader(groupCount.x, groupCount.y, groupCount.z);
}

}   // namespace gp::rdg::detail
