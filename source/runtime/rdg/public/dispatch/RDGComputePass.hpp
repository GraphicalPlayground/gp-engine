// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBuilder.hpp"
#include "containers/strings/Name.hpp"
#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "dispatch/RDGGroupCount.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "shaders/RDGShaderParameterTable.hpp"

namespace gp::rdg
{

/// @brief Everything a compute pass needs to find its shader, its pipeline, and the shader's binding table.
/// @details Holds persistent handles, never RHI pointers, so a hot reload between frames is picked up on the next
///          dispatch without touching the pass code.
struct RDGComputeShader
{
    /// @brief Registry owning `shader` and its binding table.
    const RuntimeShaderRegistry* shaders{ nullptr };

    /// @brief Cache owning `pipeline`; resolving rebuilds it lazily after a shader swap.
    RuntimePSOCache* pipelines{ nullptr };

    /// @brief Compute shader handle.
    ShaderAssetHandle shader{};

    /// @brief Compute pipeline built from `shader`.
    PipelineHandle pipeline{};
};

/// @brief Where an indirect dispatch reads its `{ groupsX, groupsY, groupsZ }` record.
struct RDGIndirectDispatch
{
    /// @brief Argument buffer; a null handle means "no work this frame".
    RDGBufferHandle args{};

    /// @brief Byte offset of the record in `args`.
    gp::UInt32 byteOffset{ 0u };
};

namespace detail
{

/// @brief Looks up the binding table of `shader` at setup time.
/// @param[in] shader Compute shader reference.
/// @return Binding table, or `nullptr` when the registry is missing or the shader is not registered.
[[nodiscard]] GP_RDG_API const RDGShaderBindingTable* findComputeBindings(const RDGComputeShader& shader) noexcept;

/// @brief Reports whether `groupCount` dispatches no thread group.
/// @param[in] groupCount Thread group grid.
/// @return True when any axis is zero.
[[nodiscard]] constexpr bool isEmptyDispatch(const RDGGroupCount groupCount) noexcept
{
    return groupCount.x == 0u || groupCount.y == 0u || groupCount.z == 0u;
}

/// @brief Records one compute dispatch: pipeline, shader parameters bound by name, then `dispatchComputeShader`.
/// @details Records nothing when `groupCount` is empty or when the pipeline, the shader or its binding table does not
///          resolve, so a shader that failed to compile leaves the pass empty rather than dispatching stale state.
/// @param[in] ctx Execution context of the pass.
/// @param[in] shader Compute shader reference.
/// @param[in] groupCount Thread group grid.
/// @param[in] table Member table of the parameter struct.
/// @param[in] params Pointer to the parameter struct described by `table`.
GP_RDG_API void executeComputePass(
    const RDGPassExecutionContext& ctx,
    const RDGComputeShader& shader,
    RDGGroupCount groupCount,
    RDGShaderParameterTable table,
    const void* params
) noexcept;

/// @brief Records one indirect compute dispatch: pipeline, shader parameters bound by name, then
///        `dispatchIndirectComputeShader`.
/// @details Records nothing when `dispatch.args` is null or does not resolve, or when the pipeline, the shader or its
///          binding table does not resolve, as `executeComputePass()` does.
/// @param[in] ctx Execution context of the pass.
/// @param[in] shader Compute shader reference.
/// @param[in] dispatch Argument buffer and byte offset.
/// @param[in] table Member table of the parameter struct.
/// @param[in] params Pointer to the parameter struct described by `table`.
GP_RDG_API void executeIndirectComputePass(
    const RDGPassExecutionContext& ctx,
    const RDGComputeShader& shader,
    RDGIndirectDispatch dispatch,
    RDGShaderParameterTable table,
    const void* params
) noexcept;

}   // namespace detail

/// @brief Adds a compute pass whose graph edges and shader bindings both come from one parameter struct.
/// @details Setup copies `params` into the pass payload and calls `RDGPassBuilder::declareShaderParameters()` with the
///          shader's binding table, so members the compiler stripped declare no edge. Execute resolves the pipeline,
///          binds every member at the slot the shader reflects for its name (`bindShaderParameters()`), and dispatches
///          `groupCount`. A member the shader uses but whose handle is null rejects the pass at setup.
///
///          Two cases keep the pass in the graph without a dispatch, so the passes that read its outputs still find a
///          producer: an empty `groupCount` (no work this frame: null members are skipped instead of rejected), and a
///          shader that is not registered (graph-only hosts: every member counts as used and declares its edge).
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] name Interned diagnostic name.
/// @param[in] params Parameter struct; its handles must belong to the active graph.
/// @param[in] shader Compute shader reference.
/// @param[in] groupCount Thread group grid.
/// @param[in] extraFlags Flags added to `Compute` (`AsyncCompute`, `NeverCull`).
/// @return Handle of the pass, or invalid if the pass could not be added.
template <IsShaderParameterStruct InParams>
RDGPassHandle addComputePass(
    RDGBuilder& builder,
    const gp::Name name,
    const InParams& params,
    const RDGComputeShader& shader,
    const RDGGroupCount groupCount,
    const RDGPassFlags extraFlags = RDGPassFlags::None
) noexcept
{
    /// @brief Arena payload of one dispatch.
    struct PassData
    {
        /// @brief Copy of the caller's parameter struct.
        InParams params;

        /// @brief Shader and pipeline to dispatch.
        RDGComputeShader shader;

        /// @brief Thread group grid.
        RDGGroupCount groupCount;
    };

    const RDGShaderBindingTable* const bindings = detail::findComputeBindings(shader);
    const RDGNullParameterPolicy nullPolicy =
        detail::isEmptyDispatch(groupCount) ? RDGNullParameterPolicy::Skip : RDGNullParameterPolicy::Reject;
    return builder.addPass<PassData>(
        name,
        RDGPassFlags::Compute | extraFlags,
        [&params, &shader, groupCount, bindings, nullPolicy](RDGPassBuilder& passBuilder, PassData& data) -> void
    {
        data.params = params;
        data.shader = shader;
        data.groupCount = groupCount;
        static_cast<void>(passBuilder.declareShaderParameters(params, bindings, nullPolicy));
    },
        [](const RDGPassExecutionContext& ctx, const PassData& data) -> void
    {
        detail::executeComputePass(
            ctx, data.shader, data.groupCount, InParams::getShaderParameterTable(), &data.params
        );
    }
    );
}

/// @brief Adds a compute pass dispatched from GPU-written arguments, whose graph edges and shader bindings both come
///        from one parameter struct.
/// @details Same contract as `addComputePass()`, with the group grid read from `dispatch.args` at
///          `dispatch.byteOffset`: setup declares `dispatch.args` as indirect arguments (it may also be a member of
///          `params`: both reads merge into one edge), then the members. A null `dispatch.args` keeps the pass without
///          a dispatch and skips null members, as an empty group count does.
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] name Interned diagnostic name.
/// @param[in] params Parameter struct; its handles must belong to the active graph.
/// @param[in] shader Compute shader reference.
/// @param[in] dispatch Argument buffer and byte offset of the dispatch record.
/// @param[in] extraFlags Flags added to `Compute` (`AsyncCompute`, `NeverCull`).
/// @param[in] nullPolicy Policy for null members the shader uses when the pass dispatches. `Skip` suits members that
///            are optional by design, such as views of a feature turned off this frame.
/// @return Handle of the pass, or invalid if the pass could not be added.
template <IsShaderParameterStruct InParams>
RDGPassHandle addIndirectComputePass(
    RDGBuilder& builder,
    const gp::Name name,
    const InParams& params,
    const RDGComputeShader& shader,
    const RDGIndirectDispatch dispatch,
    const RDGPassFlags extraFlags = RDGPassFlags::None,
    const RDGNullParameterPolicy nullPolicy = RDGNullParameterPolicy::Reject
) noexcept
{
    /// @brief Arena payload of one indirect dispatch.
    struct PassData
    {
        /// @brief Copy of the caller's parameter struct.
        InParams params;

        /// @brief Shader and pipeline to dispatch.
        RDGComputeShader shader;

        /// @brief Argument buffer and byte offset.
        RDGIndirectDispatch dispatch;
    };

    const RDGShaderBindingTable* const bindings = detail::findComputeBindings(shader);
    const RDGNullParameterPolicy effectivePolicy = dispatch.args.isValid() ? nullPolicy : RDGNullParameterPolicy::Skip;
    return builder.addPass<PassData>(
        name,
        RDGPassFlags::Compute | extraFlags,
        [&params, &shader, dispatch, bindings, effectivePolicy](RDGPassBuilder& passBuilder, PassData& data) -> void
    {
        data.params = params;
        data.shader = shader;
        data.dispatch = dispatch;
        if (dispatch.args.isValid())
        {
            static_cast<void>(passBuilder.useIndirectArgsBuffer(dispatch.args));
        }
        static_cast<void>(passBuilder.declareShaderParameters(params, bindings, effectivePolicy));
    },
        [](const RDGPassExecutionContext& ctx, const PassData& data) -> void
    {
        detail::executeIndirectComputePass(
            ctx, data.shader, data.dispatch, InParams::getShaderParameterTable(), &data.params
        );
    }
    );
}

}   // namespace gp::rdg
