// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "reflection/ShaderReflectionBridge.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "reflection/ShaderReflectionData.hpp"
#include "RHIBase.hpp"
#include "shaders/Shader.hpp"
#include <utility>

namespace gp::shaderc
{

bool ShaderReflectionBridge::mapReflectedTypeToVertexElement(
    const ReflectedScalarType scalarType,
    const gp::UInt8 vectorSize,
    rhi::pipeline::VertexElementType& outElementType,
    gp::UInt16& outByteSize
) noexcept
{
    using ElemType = rhi::pipeline::VertexElementType;

    switch (scalarType)
    {
    case ReflectedScalarType::Float32:
        switch (vectorSize)
        {
        case 1u:
            outElementType = ElemType::Float1;
            outByteSize = 4u;
            return true;
        case 2u:
            outElementType = ElemType::Float2;
            outByteSize = 8u;
            return true;
        case 3u:
            outElementType = ElemType::Float3;
            outByteSize = 12u;
            return true;
        case 4u:
            outElementType = ElemType::Float4;
            outByteSize = 16u;
            return true;
        default:
            break;
        }
        break;

    case ReflectedScalarType::Float16:
        if (vectorSize == 2u)
        {
            outElementType = ElemType::Half2;
            outByteSize = 4u;
            return true;
        }
        if (vectorSize == 4u)
        {
            outElementType = ElemType::Half4;
            outByteSize = 8u;
            return true;
        }
        break;

    case ReflectedScalarType::Int16:
        if (vectorSize == 2u)
        {
            outElementType = ElemType::Short2;
            outByteSize = 4u;
            return true;
        }
        if (vectorSize == 4u)
        {
            outElementType = ElemType::Short4;
            outByteSize = 8u;
            return true;
        }
        break;

    case ReflectedScalarType::UInt16:
        if (vectorSize == 2u)
        {
            outElementType = ElemType::UShort2;
            outByteSize = 4u;
            return true;
        }
        if (vectorSize == 4u)
        {
            outElementType = ElemType::UShort4;
            outByteSize = 8u;
            return true;
        }
        break;

    case ReflectedScalarType::UInt32:
    case ReflectedScalarType::Int32:
        if (vectorSize == 1u)
        {
            outElementType = ElemType::UInt;
            outByteSize = 4u;
            return true;
        }
        if (vectorSize == 2u)
        {
            outElementType = ElemType::UInt2;
            outByteSize = 8u;
            return true;
        }
        break;

    default:
        break;
    }

    outElementType = ElemType::None;
    outByteSize = 0u;
    return false;
}

bool ShaderReflectionBridge::buildUniformBufferLayoutDesc(
    const ReflectedUniformBuffer& reflectedUB, rhi::resource::UniformBufferLayoutDesc& outDesc
) noexcept
{
    if (reflectedUB.name.isEmpty())
    {
        return false;
    }

    outDesc = rhi::resource::UniformBufferLayoutDesc(reflectedUB.name.view());
    outDesc.constantBufferSize = reflectedUB.byteSize;
    outDesc.staticSlot = reflectedUB.staticSlot;
    outDesc.bindingFlags = rhi::resource::isUniformBufferStaticSlotValid(reflectedUB.staticSlot)
                               ? rhi::shader::UniformBufferBindingFlags::StaticAndShader
                               : rhi::shader::UniformBufferBindingFlags::Shader;
    static_cast<void>(outDesc.computeHash());
    return true;
}

bool ShaderReflectionBridge::buildVertexDeclarationElements(
    const ShaderReflectionData& reflection,
    const gp::UInt8 streamIndex,
    rhi::pipeline::VertexDeclarationElementList& outElements,
    gp::UInt16& outVertexStride
) noexcept
{
    outElements.clear();
    outVertexStride = 0u;

    if (reflection.frequency != rhi::shader::ShaderFrequency::Vertex)
    {
        return false;
    }
    if (reflection.stageInputs.size() > rhi::kMaxVertexElementCount)
    {
        return false;
    }

    // Sort stage inputs by ascending hardware attribute location for deterministic stream packing.
    gp::Vector<const ReflectedStageVariable*> sortedInputs{};
    sortedInputs.reserve(reflection.stageInputs.size());
    for (const ReflectedStageVariable& input: reflection.stageInputs)
    {
        sortedInputs.pushBack(&input);
    }

    sortedInputs.stableSort(
        [](const ReflectedStageVariable* const lhs, const ReflectedStageVariable* const rhs) noexcept -> bool
    {
        return lhs->location < rhs->location;
    }
    );

    gp::UInt16 currentOffset = 0u;
    for (const ReflectedStageVariable* const input: sortedInputs)
    {
        rhi::pipeline::VertexElementType elementType = rhi::pipeline::VertexElementType::None;
        gp::UInt16 attrBytes = 0u;
        if (!mapReflectedTypeToVertexElement(input->scalarType, input->vectorSize, elementType, attrBytes))
        {
            outElements.clear();
            outVertexStride = 0u;
            return false;
        }

        if ((currentOffset > 0xFFu) || (input->location > 0xFFu))
        {
            outElements.clear();
            outVertexStride = 0u;
            return false;
        }

        outElements.pushBack(
            rhi::pipeline::VertexElement(
                streamIndex,
                static_cast<gp::UInt8>(currentOffset),
                elementType,
                static_cast<gp::UInt8>(input->location),
                0u,
                false
            )
        );
        currentOffset = static_cast<gp::UInt16>(currentOffset + attrBytes);
    }

    for (rhi::pipeline::VertexElement& element: outElements)
    {
        element.stride = currentOffset;
    }
    outVertexStride = currentOffset;
    return true;
}

void ShaderReflectionBridge::populateShaderValidationData(
    const ShaderReflectionData& reflection, rhi::shader::Shader& outShader
) noexcept
{
    if (!reflection.debugName.isEmpty())
    {
        outShader.setDebugShaderName(reflection.debugName.view());
    }
    else if (!reflection.entryPointName.isEmpty())
    {
        outShader.setDebugShaderName(reflection.entryPointName.view());
    }

#if GP_RHI_INCLUDE_SHADER_DEBUG_DATA
    gp::Vector<gp::Name> ubNames{};
    ubNames.reserve(reflection.uniformBuffers.size());
    for (const ReflectedUniformBuffer& ub: reflection.uniformBuffers)
    {
        ubNames.pushBack(gp::Name(ub.name.view()));
    }
    outShader.setUniformBufferNames(std::move(ubNames));
    outShader.setCodeValidationStrides(reflection.validationStrides);
    outShader.setCodeValidationSRVTypes(reflection.validationSRVTypes);
    outShader.setCodeValidationUAVTypes(reflection.validationUAVTypes);
    outShader.setCodeValidationUBSizes(reflection.validationUBSizes);
#endif
}

void ShaderReflectionBridge::buildBindingTable(
    const ShaderReflectionData& reflection, rdg::RDGShaderBindingTable& outTable
) noexcept
{
    outTable.clear();
    for (const ReflectedResourceBinding& reflected: reflection.bindings)
    {
        if (reflected.name.isEmpty() || reflected.isBindless)
        {
            continue;
        }
        rdg::RDGShaderBinding binding{};
        binding.nameHash = rdg::hashShaderParameterName(reflected.name.view());
        binding.set = reflected.set;
        binding.binding = reflected.binding;
        binding.arrayCount = reflected.arrayCount;
        binding.type = toBindingType(reflected.bindingClass);
        static_cast<void>(outTable.addBinding(binding));
    }
}

rdg::RDGShaderBindingType ShaderReflectionBridge::toBindingType(const ReflectedBindingClass bindingClass) noexcept
{
    switch (bindingClass)
    {
    case ReflectedBindingClass::UniformBuffer:
        return rdg::RDGShaderBindingType::UniformBuffer;
    case ReflectedBindingClass::Sampler:
        return rdg::RDGShaderBindingType::Sampler;
    case ReflectedBindingClass::SampledTexture:
        return rdg::RDGShaderBindingType::SampledTexture;
    case ReflectedBindingClass::StorageTexture:
        return rdg::RDGShaderBindingType::StorageTexture;
    case ReflectedBindingClass::ReadOnlyBuffer:
        return rdg::RDGShaderBindingType::ReadOnlyBuffer;
    case ReflectedBindingClass::StorageBuffer:
        return rdg::RDGShaderBindingType::StorageBuffer;
    case ReflectedBindingClass::InputAttachment:
        return rdg::RDGShaderBindingType::InputAttachment;
    case ReflectedBindingClass::AccelerationStructure:
        return rdg::RDGShaderBindingType::AccelerationStructure;
    default:
        break;
    }
    return rdg::RDGShaderBindingType::Unknown;
}

}   // namespace gp::shaderc
