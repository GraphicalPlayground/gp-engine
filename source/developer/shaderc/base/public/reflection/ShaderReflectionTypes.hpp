// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "reflection/ShaderReflectionEnums.hpp"
#include "resources/UniformBufferEnums.hpp"
#include "RHIDefinitions.hpp"
#include "shaders/ShaderEnums.hpp"

namespace gp::shaderc
{

/// @brief Reflected shader resource binding slot (buffer, texture, sampler, input attachment, or AS).
struct ReflectedResourceBinding
{
    /// @brief HLSL variable identifier name.
    gp::String name{};

    /// @brief High-level descriptor class.
    ReflectedBindingClass bindingClass{ ReflectedBindingClass::Unknown };

    /// @brief Concrete RHI resource binding kind used for runtime validation.
    rhi::shader::ShaderCodeResourceBindingType rhiBindingType{ rhi::shader::ShaderCodeResourceBindingType::Invalid };

    /// @brief Descriptor set (or HLSL register space) index.
    gp::UInt32 set{ 0u };

    /// @brief Binding slot index within `set`.
    gp::UInt32 binding{ 0u };

    /// @brief Array element count (`1` for non-array resources, `0` for unbounded bindless arrays).
    gp::UInt32 arrayCount{ 1u };

    /// @brief Element stride in bytes for structured buffers (`0` for non-structured resources).
    gp::UInt32 elementStride{ 0u };

    /// @brief True when this binding indexes into a bindless descriptor heap.
    bool isBindless{ false };

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Binding to compare against.
    /// @return True when all fields match.
    [[nodiscard]] bool operator==(const ReflectedResourceBinding& rhs) const noexcept
    {
        return (name == rhs.name) && (bindingClass == rhs.bindingClass) && (rhiBindingType == rhs.rhiBindingType) &&
               (set == rhs.set) && (binding == rhs.binding) && (arrayCount == rhs.arrayCount) &&
               (elementStride == rhs.elementStride) && (isBindless == rhs.isBindless);
    }
};

/// @brief Reflected scalar, vector, matrix, or array member inside a uniform buffer or push constant block.
struct ReflectedUniformBufferMember
{
    /// @brief Member identifier name (dot-qualified for nested structs, e.g., `"camera.viewProj"`).
    gp::String name{};

    /// @brief Byte offset relative to the start of the enclosing buffer block.
    gp::UInt32 byteOffset{ 0u };

    /// @brief Total byte size occupied by this member (including array elements and matrix padding).
    gp::UInt32 byteSize{ 0u };

    /// @brief Scalar element primitive type.
    ReflectedScalarType scalarType{ ReflectedScalarType::Unknown };

    /// @brief Component count for scalars (`1`) or vectors (`2..4`).
    gp::UInt8 vectorSize{ 1u };

    /// @brief Row count for matrices (`1` for scalars/vectors).
    gp::UInt8 matrixRows{ 1u };

    /// @brief Column count for matrices (`1` for scalars/vectors).
    gp::UInt8 matrixColumns{ 1u };

    /// @brief Array element count (`1` for non-arrays).
    gp::UInt32 arrayCount{ 1u };

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Member to compare against.
    /// @return True when all fields match.
    [[nodiscard]] bool operator==(const ReflectedUniformBufferMember& rhs) const noexcept
    {
        return (name == rhs.name) && (byteOffset == rhs.byteOffset) && (byteSize == rhs.byteSize) &&
               (scalarType == rhs.scalarType) && (vectorSize == rhs.vectorSize) && (matrixRows == rhs.matrixRows) &&
               (matrixColumns == rhs.matrixColumns) && (arrayCount == rhs.arrayCount);
    }
};

/// @brief Reflected constant/uniform buffer block (`cbuffer` or `$Globals` packed globals).
struct ReflectedUniformBuffer
{
    /// @brief HLSL `cbuffer` identifier name (`"$Globals"` for loose global parameters).
    gp::String name{};

    /// @brief Descriptor set (or HLSL register space) index.
    gp::UInt32 set{ 0u };

    /// @brief Binding slot index within `set`.
    gp::UInt32 binding{ 0u };

    /// @brief Total constant buffer size in bytes.
    gp::UInt32 byteSize{ 0u };

    /// @brief Precomputed 32-bit uniform buffer layout hash (`0` if computed later by `ShaderReflectionBridge`).
    gp::UInt32 layoutHash{ 0u };

    /// @brief Optional global static uniform buffer slot, or `kMaxUniformBufferStaticSlots` when per-shader.
    rhi::resource::UniformBufferStaticSlot staticSlot{ rhi::kMaxUniformBufferStaticSlots };

    /// @brief True when this block represents loose shader globals (`$Globals`).
    bool isPackedGlobals{ false };

    /// @brief True when the matching engine uniform buffer also references embedded RHI resources.
    bool hasResources{ false };

    /// @brief Ordered list of constant members inside this uniform buffer.
    gp::Vector<ReflectedUniformBufferMember> members{};

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Uniform buffer to compare against.
    /// @return True when all metadata and members match.
    [[nodiscard]] bool operator==(const ReflectedUniformBuffer& rhs) const noexcept
    {
        return (name == rhs.name) && (set == rhs.set) && (binding == rhs.binding) && (byteSize == rhs.byteSize) &&
               (layoutHash == rhs.layoutHash) && (staticSlot == rhs.staticSlot) &&
               (isPackedGlobals == rhs.isPackedGlobals) && (hasResources == rhs.hasResources) &&
               (members == rhs.members);
    }
};

/// @brief Reflected push-constant / root-constant block.
struct ReflectedPushConstantRange
{
    /// @brief Push constant block identifier name.
    gp::String name{};

    /// @brief Starting byte offset inside the push constant range.
    gp::UInt32 byteOffset{ 0u };

    /// @brief Total size in bytes of the push constant range.
    gp::UInt32 byteSize{ 0u };

    /// @brief Members contained within this push constant block.
    gp::Vector<ReflectedUniformBufferMember> members{};

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Push constant range to compare against.
    /// @return True when all fields and members match.
    [[nodiscard]] bool operator==(const ReflectedPushConstantRange& rhs) const noexcept
    {
        return (name == rhs.name) && (byteOffset == rhs.byteOffset) && (byteSize == rhs.byteSize) &&
               (members == rhs.members);
    }
};

/// @brief Reflected stage input or output variable (e.g. vertex attributes or pixel render target outputs).
struct ReflectedStageVariable
{
    /// @brief HLSL parameter or struct member name.
    gp::String name{};

    /// @brief HLSL semantic name (e.g., `"POSITION"`, `"TEXCOORD"`, `"SV_Target"`).
    gp::String semanticName{};

    /// @brief Semantic index (e.g., `0` for `TEXCOORD0`, `1` for `TEXCOORD1`).
    gp::UInt32 semanticIndex{ 0u };

    /// @brief Hardware attribute or output location index.
    gp::UInt32 location{ 0u };

    /// @brief Scalar element primitive type.
    ReflectedScalarType scalarType{ ReflectedScalarType::Unknown };

    /// @brief Number of scalar components (`1..4`).
    gp::UInt8 vectorSize{ 1u };

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Stage variable to compare against.
    /// @return True when all fields match.
    [[nodiscard]] bool operator==(const ReflectedStageVariable& rhs) const noexcept
    {
        return (name == rhs.name) && (semanticName == rhs.semanticName) && (semanticIndex == rhs.semanticIndex) &&
               (location == rhs.location) && (scalarType == rhs.scalarType) && (vectorSize == rhs.vectorSize);
    }
};

/// @brief Reflected pipeline specialization constant declared by a shader.
struct ReflectedSpecializationConstant
{
    /// @brief Constant identifier name.
    gp::String name{};

    /// @brief SPIR-V `SpecId` / backend specialization constant identifier.
    gp::UInt32 constantId{ 0u };

    /// @brief Scalar type of the constant.
    ReflectedScalarType scalarType{ ReflectedScalarType::UInt32 };

    /// @brief Raw 32-bit default value bit-pattern baked into the shader.
    gp::UInt32 defaultValueBits{ 0u };

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Constant to compare against.
    /// @return True when all fields match.
    [[nodiscard]] bool operator==(const ReflectedSpecializationConstant& rhs) const noexcept
    {
        return (name == rhs.name) && (constantId == rhs.constantId) && (scalarType == rhs.scalarType) &&
               (defaultValueBits == rhs.defaultValueBits);
    }
};

}   // namespace gp::shaderc
