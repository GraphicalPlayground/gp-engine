// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "shaders/RDGShaderParameterTable.hpp"

namespace gp::renderer::deferred
{

/// @brief Records a clearing compute pass: dispatches `groupCount`, or clears `fallbackOutput` to opaque black.
/// @details Clears when the dispatch is empty or the pipeline or shader does not resolve.
/// @param[in] ctx Execution context of the pass.
/// @param[in] shader Compute shader reference.
/// @param[in] groupCount Thread group grid.
/// @param[in] table Member table of the parameter struct.
/// @param[in] params Pointer to the parameter struct described by `table`.
/// @param[in] fallbackOutput Output view cleared when the pass cannot dispatch.
void executeClearingComputePass(
    const RDGPassExecutionContext& ctx,
    const gp::rdg::RDGComputeShader& shader,
    gp::rdg::RDGGroupCount groupCount,
    gp::rdg::RDGShaderParameterTable table,
    const void* params,
    RDGUAVHandle fallbackOutput
) noexcept;

/// @brief Adds a compute pass that always defines its main output: it dispatches, or clears that output to opaque
///        black.
/// @details `gp::rdg::addComputePass()` leaves an undispatchable pass empty. A pass whose output every later pass reads
///          (scene color, the TAA resolve) must still produce a defined image when there is no view or its shader is
///          missing, so this variant clears `fallbackOutput` instead. Edges and bindings come from `params` exactly as
///          in `addComputePass()`; an empty `groupCount` skips null members instead of rejecting them.
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] name Interned diagnostic name.
/// @param[in] params Parameter struct; its handles must belong to the active graph.
/// @param[in] shader Compute shader reference.
/// @param[in] groupCount Thread group grid; empty when no view is rendered.
/// @param[in] fallbackOutput Member holding the output cleared when the pass cannot dispatch.
/// @param[in] extraFlags Flags added to `Compute`.
/// @return Handle of the pass, or invalid if the pass could not be added.
template <gp::rdg::IsShaderParameterStruct InParams>
gp::rdg::RDGPassHandle addClearingComputePass(
    gp::rdg::RDGBuilder& builder,
    const gp::Name name,
    const InParams& params,
    const gp::rdg::RDGComputeShader& shader,
    const gp::rdg::RDGGroupCount groupCount,
    RDGUAVHandle InParams::* const fallbackOutput,
    const RDGPassFlags extraFlags = RDGPassFlags::None
) noexcept
{
    /// @brief Arena payload of one clearing dispatch.
    struct PassData
    {
        /// @brief Copy of the caller's parameter struct.
        InParams params;

        /// @brief Shader and pipeline to dispatch.
        gp::rdg::RDGComputeShader shader;

        /// @brief Thread group grid.
        gp::rdg::RDGGroupCount groupCount;

        /// @brief Output cleared when the pass cannot dispatch.
        RDGUAVHandle fallbackOutput;
    };

    const gp::rdg::RDGShaderBindingTable* const bindings = gp::rdg::detail::findComputeBindings(shader);
    // Without work the pass only clears its output, so the inputs it would bind may be null.
    const gp::rdg::RDGNullParameterPolicy nullPolicy = gp::rdg::detail::isEmptyDispatch(groupCount)
                                                           ? gp::rdg::RDGNullParameterPolicy::Skip
                                                           : gp::rdg::RDGNullParameterPolicy::Reject;
    return builder.addPass<PassData>(
        name,
        RDGPassFlags::Compute | extraFlags,
        [&params, &shader, groupCount, fallbackOutput, bindings, nullPolicy](
            RDGPassBuilder& passBuilder, PassData& data
        ) -> void
    {
        data.params = params;
        data.shader = shader;
        data.groupCount = groupCount;
        data.fallbackOutput = params.*fallbackOutput;
        static_cast<void>(passBuilder.declareShaderParameters(params, bindings, nullPolicy));
    },
        [](const RDGPassExecutionContext& ctx, const PassData& data) -> void
    {
        executeClearingComputePass(
            ctx, data.shader, data.groupCount, InParams::getShaderParameterTable(), &data.params, data.fallbackOutput
        );
    }
    );
}

}   // namespace gp::renderer::deferred
