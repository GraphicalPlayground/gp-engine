// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterTable.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::rdg
{

/// @brief Reports whether a member of `kind` may bind to a shader binding of `type`.
/// @details Buffers accept both reflected buffer classes: a `StructuredBuffer` and an `RWStructuredBuffer` are both
///          storage-buffer descriptors, and the read-only flag only reflects whether the shader writes it. `Unknown`
///          (a table filled without reflection) accepts every kind.
/// @param[in] kind Member kind from the parameter struct.
/// @param[in] type Binding class from the shader.
/// @return True when binding the member to that slot is well-formed.
[[nodiscard]] GP_RDG_API bool
    isShaderParameterCompatible(RDGShaderParameterKind kind, RDGShaderBindingType type) noexcept;

/// @brief Records every member of a shader parameter struct into `outParams` at the slot the shader assigned to it.
/// @details Walks `table` in declaration order. Each member's name hash is resolved through `bindings`:
///          - a name the shader does not expose (stripped by the compiler, or never declared) is skipped, so it never
///            shifts another member's slot;
///          - otherwise the member's RHI object is resolved through `resolver` and recorded at `binding.binding`
///            (constants as one byte range at offset `0` of the globals buffer).
///          A member whose kind does not fit the reflected binding class, or whose handle resolves to nothing, fires
///          `GP_CHECKF` and is skipped.
/// @note Execute-time only; allocation-free beyond `outParams`' own arenas.
/// @param[in] resolver Resolver of the executing pass.
/// @param[in] bindings Binding table of the shader the pass dispatches.
/// @param[in] table Member table of the struct.
/// @param[in] params Pointer to the struct instance described by `table`.
/// @param[in,out] outParams Batched parameter stream receiving the bindings.
/// @return True if every member the shader exposes was bound; false if any was skipped as malformed.
[[nodiscard]] GP_RDG_API bool bindShaderParameters(
    const RDGResourceResolver& resolver,
    const RDGShaderBindingTable& bindings,
    RDGShaderParameterTable table,
    const void* params,
    rhi::shader::BatchedShaderParameters& outParams
) noexcept;

/// @brief Typed overload of `bindShaderParameters()` reading the table from `InParams`.
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @param[in] resolver Resolver of the executing pass.
/// @param[in] bindings Binding table of the shader the pass dispatches.
/// @param[in] params Struct instance.
/// @param[in,out] outParams Batched parameter stream receiving the bindings.
/// @return True if every member the shader exposes was bound.
template <IsShaderParameterStruct InParams>
[[nodiscard]] bool bindShaderParameters(
    const RDGResourceResolver& resolver,
    const RDGShaderBindingTable& bindings,
    const InParams& params,
    rhi::shader::BatchedShaderParameters& outParams
) noexcept
{
    return bindShaderParameters(resolver, bindings, InParams::getShaderParameterTable(), &params, outParams);
}

}   // namespace gp::rdg
