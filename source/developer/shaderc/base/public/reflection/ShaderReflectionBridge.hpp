// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "pipeline/PipelineEnums.hpp"
#include "pipeline/VertexDeclarationDesc.hpp"
#include "reflection/ShaderReflectionEnums.hpp"
#include "resources/UniformBufferLayoutDesc.hpp"
#include "ShaderC.hpp"
#include "shaders/RDGShaderBindingTable.hpp"

namespace gp::rhi::shader
{
class Shader;
}   // namespace gp::rhi::shader

namespace gp::shaderc
{

struct ReflectedUniformBuffer;
struct ShaderReflectionData;

/// @brief Auto-population bridge translating `ShaderReflectionData` into concrete `rhi/base` descriptors and metadata.
/// @details Eliminates manual slot/layout boilerplate by deriving deterministic `UniformBufferLayoutDesc` hashes,
///          packed `VertexDeclarationElementList` streams, and `rhi::shader::Shader` debug validation tables directly
///          from offline shader reflection.
class GP_SHADERC_API ShaderReflectionBridge final
{
public:
    ShaderReflectionBridge() = delete;
    ~ShaderReflectionBridge() = delete;

    /// @brief Maps a reflected `(scalarType, vectorSize)` pair to the matching RHI `VertexElementType` and byte size.
    /// @param[in] scalarType Reflected scalar primitive type.
    /// @param[in] vectorSize Component count (`1..4`).
    /// @param[out] outElementType Receives the matching `rhi::pipeline::VertexElementType`.
    /// @param[out] outByteSize Receives the packed attribute size in bytes.
    /// @return True if a direct RHI vertex element mapping exists; false for unsupported combinations.
    [[nodiscard]] static bool mapReflectedTypeToVertexElement(
        ReflectedScalarType scalarType,
        gp::UInt8 vectorSize,
        rhi::pipeline::VertexElementType& outElementType,
        gp::UInt16& outByteSize
    ) noexcept;

    /// @brief Auto-populates a `rhi::resource::UniformBufferLayoutDesc` from a `ReflectedUniformBuffer` and computes
    ///        its deterministic 32-bit layout hash.
    /// @param[in] reflectedUB Reflected uniform buffer block.
    /// @param[out] outDesc Cleared and populated with name, constant size, static slot, binding flags, and hash.
    /// @return True on success; false if `reflectedUB.name` is empty.
    [[nodiscard]] static bool buildUniformBufferLayoutDesc(
        const ReflectedUniformBuffer& reflectedUB, rhi::resource::UniformBufferLayoutDesc& outDesc
    ) noexcept;

    /// @brief Auto-populates a packed `rhi::pipeline::VertexDeclarationElementList` from a vertex shader's reflected
    ///        `stageInputs`.
    /// @details Sorts reflected vertex inputs by ascending hardware `location`, maps each attribute to its RHI
    ///          `VertexElementType`, packs sequential byte offsets within `streamIndex`, and writes the final vertex
    ///          stride into every `VertexElement` and `outVertexStride`.
    /// @param[in] reflection Reflected vertex shader payload (`frequency == Vertex`).
    /// @param[in] streamIndex Vertex buffer stream binding slot assigned to all generated elements.
    /// @param[out] outElements Cleared and populated with sorted `VertexElement` descriptors.
    /// @param[out] outVertexStride Receives the total packed vertex stride in bytes.
    /// @return True on success; false if `reflection` is not a Vertex shader, exceeds `kMaxVertexElementCount`, or
    ///         contains an unmappable attribute type.
    [[nodiscard]] static bool buildVertexDeclarationElements(
        const ShaderReflectionData& reflection,
        gp::UInt8 streamIndex,
        rhi::pipeline::VertexDeclarationElementList& outElements,
        gp::UInt16& outVertexStride
    ) noexcept;

    /// @brief Populates debug name, uniform buffer names, and runtime validation tables on a `rhi::shader::Shader`.
    /// @details Populates `setDebugShaderName`, `setUniformBufferNames`, `setCodeValidationStrides`,
    ///          `setCodeValidationSRVTypes`, `setCodeValidationUAVTypes`, and `setCodeValidationUBSizes` when
    ///          `GP_RHI_INCLUDE_SHADER_DEBUG_DATA` is enabled; safely no-ops debug-only fields in shipping builds.
    /// @param[in] reflection Reflected shader metadata.
    /// @param[in,out] outShader Target RHI shader object to populate.
    static void
        populateShaderValidationData(const ShaderReflectionData& reflection, rhi::shader::Shader& outShader) noexcept;

    /// @brief Converts the reflected resource bindings into the render graph's runtime binding table.
    /// @details One entry per named, non-bindless binding (uniform buffers included, so the loose globals land under
    ///          `rdg::kShaderGlobalConstantsName`), keyed by the same FNV-1a name hash as `ShaderParameterMap`. Slots
    ///          are the final ones after the backend compacted the bindings the optimizer stripped, which is what lets
    ///          a pass bind by name without ever shifting a slot.
    /// @param[in] reflection Reflected shader metadata.
    /// @param[out] outTable Cleared and filled with one entry per binding.
    static void
        buildBindingTable(const ShaderReflectionData& reflection, rdg::RDGShaderBindingTable& outTable) noexcept;

    /// @brief Maps a reflected descriptor class to the render graph's binding type.
    /// @param[in] bindingClass Reflected descriptor class.
    /// @return Matching `rdg::RDGShaderBindingType` (`Unknown` for `Unknown`).
    [[nodiscard]] static rdg::RDGShaderBindingType toBindingType(ReflectedBindingClass bindingClass) noexcept;
};

}   // namespace gp::shaderc
