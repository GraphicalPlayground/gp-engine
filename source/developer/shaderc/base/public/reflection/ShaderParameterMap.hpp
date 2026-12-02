// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "reflection/ShaderReflectionEnums.hpp"
#include "ShaderC.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::rhi::shader
{
struct BatchedShaderParameters;
}   // namespace gp::rhi::shader

namespace gp::shaderc
{

struct ShaderReflectionData;

/// @brief Compact parameter lookup entry mapping a shader parameter name hash to its hardware binding or constant span.
struct ShaderParameterBinding
{
    /// @brief 64-bit FNV-1a hash of `name` for O(1)/cache-friendly lookup.
    gp::UInt64 nameHash{ 0ULL };

    /// @brief Original HLSL parameter identifier name.
    gp::String name{};

    /// @brief Descriptor binding class (for resources) or `UniformBuffer` (for `$Globals` constant members).
    ReflectedBindingClass bindingClass{ ReflectedBindingClass::Unknown };

    /// @brief Descriptor set (or HLSL register space) index.
    gp::UInt32 set{ 0u };

    /// @brief Hardware binding slot index (or constant buffer register index for packed globals).
    gp::UInt32 binding{ 0u };

    /// @brief Byte offset inside the packed globals buffer (zero for non-constant resource bindings).
    gp::UInt32 byteOffset{ 0u };

    /// @brief Byte size of a constant member (zero for non-constant resource bindings).
    gp::UInt32 byteSize{ 0u };

    /// @brief True when this entry refers to a constant member inside `$Globals` packed globals.
    bool isConstantMember{ false };
};

/// @brief Zero-allocation draw-time parameter lookup table auto-populated from `ShaderReflectionData`.
/// @details Indexes every resource binding, named uniform buffer, and `$Globals` loose constant member by 64-bit
///          FNV-1a name hash so high-level render passes and materials can bind parameters by name into
///          `rhi::shader::BatchedShaderParameters` without hardcoding register indices.
class GP_SHADERC_API ShaderParameterMap
{
public:
    /// @brief Constructs an empty parameter map.
    ShaderParameterMap() noexcept = default;

    /// @brief Rebuilds this lookup table from a reflected shader payload.
    /// @param[in] reflection Source `ShaderReflectionData`.
    void buildFromReflection(const ShaderReflectionData& reflection) noexcept;

    /// @brief Looks up a parameter binding by its HLSL identifier name.
    /// @param[in] name Parameter name to query.
    /// @return Pointer to the matching `ShaderParameterBinding`, or `nullptr` if absent.
    [[nodiscard]] const ShaderParameterBinding* find(gp::StringView name) const noexcept;

    /// @brief Looks up a parameter binding directly by its precomputed 64-bit FNV-1a name hash.
    /// @param[in] nameHash Precomputed 64-bit FNV-1a hash of the parameter name.
    /// @return Pointer to the matching `ShaderParameterBinding`, or `nullptr` if absent.
    [[nodiscard]] const ShaderParameterBinding* findByHash(gp::UInt64 nameHash) const noexcept;

    /// @brief Binds a loose `$Globals` constant parameter by name into `outBatchedParams`.
    /// @details Verifies that the parameter exists, is a constant member, and that `sizeInBytes <= entry.byteSize`
    ///          before recording the byte span via `BatchedShaderParameters::setShaderParameter()`.
    /// @param[in] name Constant parameter name inside `$Globals`.
    /// @param[in] data Pointer to source constant bytes.
    /// @param[in] sizeInBytes Number of bytes to copy (must be `> 0` and `<=` reflected member byte size).
    /// @param[in,out] outBatchedParams Target RHI batched parameter stream.
    /// @return True if bound; false if the parameter was not found, is not a constant, or size exceeds reflected
    /// bounds.
    [[nodiscard]] bool bindConstant(
        gp::StringView name,
        const void* data,
        gp::UInt32 sizeInBytes,
        rhi::shader::BatchedShaderParameters& outBatchedParams
    ) const noexcept;

    /// @brief Removes all entries from the parameter map.
    void clear() noexcept;

    /// @brief Reports whether the parameter map contains zero entries.
    /// @return True when empty.
    [[nodiscard]] bool isEmpty() const noexcept
    {
        return m_entries.isEmpty();
    }

    /// @brief Returns the total number of indexed parameters.
    /// @return Parameter count.
    [[nodiscard]] gp::USize getEntryCount() const noexcept
    {
        return m_entries.size();
    }

    /// @brief Returns a read-only view over all indexed parameter bindings.
    /// @return Contiguous view of `ShaderParameterBinding` entries.
    [[nodiscard]] gp::ConstVectorView<ShaderParameterBinding> getEntries() const noexcept
    {
        return gp::ConstVectorView<ShaderParameterBinding>(m_entries);
    }

private:
    gp::Vector<ShaderParameterBinding> m_entries{};
};

}   // namespace gp::shaderc
