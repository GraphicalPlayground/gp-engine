// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "dispatch/RDGComputePass.hpp"
#include "commands/CommandList.hpp"
#include "core/RDGTypes.hpp"
#include "resources/RDGResourceResolver.hpp"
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

namespace
{

/// @brief Resolves the pipeline, the shader and its binding table, then binds them and `params` on `ctx.cmdList`.
/// @param[in] ctx Execution context of the pass.
/// @param[in] shader Compute shader reference.
/// @param[in] table Member table of the parameter struct.
/// @param[in] params Pointer to the parameter struct described by `table`.
/// @return False, with nothing recorded, when any of the three does not resolve.
[[nodiscard]] bool bindComputePass(
    const RDGPassExecutionContext& ctx,
    const RDGComputeShader& shader,
    const RDGShaderParameterTable table,
    const void* const params
) noexcept
{
    rhi::pipeline::ComputePipelineState* const pipeline =
        (shader.pipelines != nullptr) ? shader.pipelines->resolveComputePipeline(shader.pipeline) : nullptr;
    rhi::shader::ComputeShader* const computeShader =
        (shader.shaders != nullptr) ? shader.shaders->getShaderAs<rhi::shader::ComputeShader>(shader.shader) : nullptr;
    const RDGShaderBindingTable* const bindings = findComputeBindings(shader);
    if (pipeline == nullptr || computeShader == nullptr || bindings == nullptr)
    {
        return false;
    }

    ctx.cmdList.setComputePipelineState(pipeline);
    rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
    static_cast<void>(bindShaderParameters(ctx.resources, *bindings, table, params, batched));
    ctx.cmdList.setBatchedShaderParameters(computeShader, batched);
    return true;
}

}   // namespace

void executeComputePass(
    const RDGPassExecutionContext& ctx,
    const RDGComputeShader& shader,
    const RDGGroupCount groupCount,
    const RDGShaderParameterTable table,
    const void* const params
) noexcept
{
    if (isEmptyDispatch(groupCount) || !bindComputePass(ctx, shader, table, params))
    {
        return;
    }
    ctx.cmdList.dispatchComputeShader(groupCount.x, groupCount.y, groupCount.z);
}

void executeIndirectComputePass(
    const RDGPassExecutionContext& ctx,
    const RDGComputeShader& shader,
    const RDGIndirectDispatch dispatch,
    const RDGShaderParameterTable table,
    const void* const params
) noexcept
{
    rhi::resource::Buffer* const args = dispatch.args.isValid() ? ctx.resources.getBuffer(dispatch.args) : nullptr;
    if (args == nullptr || !bindComputePass(ctx, shader, table, params))
    {
        return;
    }
    ctx.cmdList.dispatchIndirectComputeShader(args, dispatch.byteOffset);
}

}   // namespace gp::rdg::detail
