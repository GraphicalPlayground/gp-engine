// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "SpirvReflector.hpp"
#include "hashing/Crc32.hpp"   // IWYU pragma: keep
#include "logging/LogMacros.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/UniformBufferLayoutDesc.hpp"
#include "SpirvEntryPointPatcher.hpp"
#include "SpirvThirdParty.hpp"   // IWYU pragma: keep
#include "VulkanShaderC.hpp"
#include "VulkanShaderFormat.hpp"
#include <algorithm>
#include <utility>

namespace gp::shaderc::vulkan
{

namespace
{

/// @brief Translates a `SpvReflectTypeDescription` numeric trait into `ReflectedScalarType`.
/// @param[in] typeDesc SPIRV-Reflect type description.
/// @return Mapped `ReflectedScalarType`.
[[nodiscard]] ReflectedScalarType mapScalarType(const SpvReflectTypeDescription* const typeDesc) noexcept
{
    if (typeDesc == nullptr)
    {
        return ReflectedScalarType::Unknown;
    }

    if ((typeDesc->type_flags & SPV_REFLECT_TYPE_FLAG_BOOL) != 0u)
    {
        return ReflectedScalarType::Bool;
    }

    const gp::UInt32 width = typeDesc->traits.numeric.scalar.width;
    if ((typeDesc->type_flags & SPV_REFLECT_TYPE_FLAG_FLOAT) != 0u)
    {
        if (width == 16u)
        {
            return ReflectedScalarType::Float16;
        }
        if (width == 32u)
        {
            return ReflectedScalarType::Float32;
        }
        if (width == 64u)
        {
            return ReflectedScalarType::Float64;
        }
    }
    else if ((typeDesc->type_flags & SPV_REFLECT_TYPE_FLAG_INT) != 0u)
    {
        const bool isSigned = (typeDesc->traits.numeric.scalar.signedness != 0u);
        if (width == 16u)
        {
            return isSigned ? ReflectedScalarType::Int16 : ReflectedScalarType::UInt16;
        }
        if (width == 32u)
        {
            return isSigned ? ReflectedScalarType::Int32 : ReflectedScalarType::UInt32;
        }
        if (width == 64u)
        {
            return isSigned ? ReflectedScalarType::Int64 : ReflectedScalarType::UInt64;
        }
    }

    return ReflectedScalarType::Unknown;
}

/// @brief Maps a `SpvReflectDescriptorType` to raw `VkDescriptorType` integer value.
/// @param[in] type SPIRV-Reflect descriptor type.
/// @return Raw `VkDescriptorType` value.
[[nodiscard]] gp::UInt32 mapToVkDescriptorType(const SpvReflectDescriptorType type) noexcept
{
    switch (type)
    {
    case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER:
        return vk_descriptor_type::kSampler;
    case SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        return vk_descriptor_type::kCombinedImageSampler;
    case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        return vk_descriptor_type::kSampledImage;
    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        return vk_descriptor_type::kStorageImage;
    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        return vk_descriptor_type::kUniformTexelBuffer;
    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        return vk_descriptor_type::kStorageTexelBuffer;
    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        return vk_descriptor_type::kUniformBuffer;
    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        return vk_descriptor_type::kStorageBuffer;
    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        return vk_descriptor_type::kUniformBufferDynamic;
    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
        return vk_descriptor_type::kStorageBufferDynamic;
    case SPV_REFLECT_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
        return vk_descriptor_type::kInputAttachment;
    case SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
        return vk_descriptor_type::kAccelerationStructureKHR;
    default:
        break;
    }

    return vk_descriptor_type::kUniformBuffer;
}

/// @brief Maps a `SpvReflectDescriptorBinding` to `ReflectedBindingClass` and `ShaderCodeResourceBindingType`.
/// @param[in] binding SPIRV-Reflect descriptor binding.
/// @param[out] outClass High-level binding class.
/// @param[out] outRhiType Concrete RHI validation binding type.
void mapDescriptorClassAndRhiType(
    const SpvReflectDescriptorBinding& binding,
    ReflectedBindingClass& outClass,
    rhi::shader::ShaderCodeResourceBindingType& outRhiType
) noexcept
{
    using RhiType = rhi::shader::ShaderCodeResourceBindingType;
    outClass = ReflectedBindingClass::Unknown;
    outRhiType = RhiType::Invalid;

    switch (binding.descriptor_type)
    {
    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        outClass = ReflectedBindingClass::UniformBuffer;
        outRhiType = RhiType::Invalid;
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER:
        outClass = ReflectedBindingClass::Sampler;
        outRhiType = RhiType::SamplerState;
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        outClass = ReflectedBindingClass::SampledTexture;
        switch (binding.image.dim)
        {
        case SpvDim2D:
            if (binding.image.ms != 0u)
            {
                outRhiType = RhiType::Texture2DMS;
            }
            else if (binding.image.arrayed != 0u)
            {
                outRhiType = RhiType::Texture2DArray;
            }
            else
            {
                outRhiType = RhiType::Texture2D;
            }
            break;
        case SpvDim3D:
            outRhiType = RhiType::Texture3D;
            break;
        case SpvDimCube:
            outRhiType = (binding.image.arrayed != 0u) ? RhiType::TextureCubeArray : RhiType::TextureCube;
            break;
        default:
            outRhiType = RhiType::Texture2D;
            break;
        }
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        outClass = ReflectedBindingClass::StorageTexture;
        switch (binding.image.dim)
        {
        case SpvDim2D:
            outRhiType = (binding.image.arrayed != 0u) ? RhiType::RWTexture2DArray : RhiType::RWTexture2D;
            break;
        case SpvDim3D:
            outRhiType = RhiType::RWTexture3D;
            break;
        case SpvDimCube:
            outRhiType = RhiType::RWTextureCube;
            break;
        default:
            outRhiType = RhiType::RWTexture2D;
            break;
        }
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        outClass = ReflectedBindingClass::ReadOnlyBuffer;
        outRhiType = RhiType::Buffer;
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        outClass = ReflectedBindingClass::StorageBuffer;
        outRhiType = RhiType::RWBuffer;
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
        if ((binding.resource_type & SPV_REFLECT_RESOURCE_FLAG_UAV) != 0u)
        {
            outClass = ReflectedBindingClass::StorageBuffer;
            outRhiType = RhiType::RWStructuredBuffer;
        }
        else
        {
            outClass = ReflectedBindingClass::ReadOnlyBuffer;
            outRhiType = RhiType::StructuredBuffer;
        }
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
        outClass = ReflectedBindingClass::InputAttachment;
        outRhiType = RhiType::Texture2D;
        break;

    case SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
        outClass = ReflectedBindingClass::AccelerationStructure;
        outRhiType = RhiType::RaytracingAccelerationStructure;
        break;

    default:
        break;
    }
}

/// @brief Recursively extracts block members from a `SpvReflectBlockVariable`.
/// @param[in] block Reflected SPIR-V block variable.
/// @param[in] prefix Dot-separated struct member prefix for nested structs.
/// @param[in,out] outMembers Destination member array.
void extractBlockMembers(
    const SpvReflectBlockVariable& block,
    const gp::StringView prefix,
    gp::Vector<ReflectedUniformBufferMember>& outMembers
) noexcept
{
    for (gp::UInt32 i = 0u; i < block.member_count; ++i)
    {
        const SpvReflectBlockVariable& member = block.members[i];
        gp::String fullName{};
        if (!prefix.isEmpty())
        {
            fullName.append(prefix);
            fullName.pushBack('.');
        }
        if (member.name != nullptr)
        {
            fullName.append(gp::StringView(member.name));
        }

        if ((member.member_count > 0u) && (member.type_description != nullptr) &&
            ((member.type_description->type_flags & SPV_REFLECT_TYPE_FLAG_STRUCT) != 0u))
        {
            extractBlockMembers(member, fullName.view(), outMembers);
            continue;
        }

        ReflectedUniformBufferMember entry{};
        entry.name = std::move(fullName);
        entry.byteOffset = member.absolute_offset;
        entry.byteSize = (member.padded_size > 0u) ? member.padded_size : member.size;
        entry.scalarType = mapScalarType(member.type_description);

        if (member.type_description != nullptr)
        {
            const gp::UInt32 vecCount = member.type_description->traits.numeric.vector.component_count;
            entry.vectorSize = (vecCount > 0u) ? static_cast<gp::UInt8>(vecCount) : 1u;

            const gp::UInt32 matRows = member.type_description->traits.numeric.matrix.row_count;
            const gp::UInt32 matCols = member.type_description->traits.numeric.matrix.column_count;
            entry.matrixRows = (matRows > 0u) ? static_cast<gp::UInt8>(matRows) : 1u;
            entry.matrixColumns = (matCols > 0u) ? static_cast<gp::UInt8>(matCols) : 1u;
        }

        gp::UInt32 totalArray = 1u;
        for (gp::UInt32 dim = 0u; dim < member.array.dims_count; ++dim)
        {
            if (member.array.dims[dim] > 0u)
            {
                totalArray *= member.array.dims[dim];
            }
        }
        entry.arrayCount = totalArray;
        outMembers.pushBack(std::move(entry));
    }
}

/// @brief Recognizes engine global immutable sampler names into `VulkanGlobalSamplerType` enumerator values.
/// @param[in] name Reflected sampler variable name.
/// @param[out] outSamplerType Receives enumerator value (`0..5`).
/// @return True if `name` matches an engine global immutable sampler.
[[nodiscard]] bool tryMatchGlobalSampler(const gp::StringView name, gp::UInt8& outSamplerType) noexcept
{
    static constexpr gp::StringView kGlobalSamplerNames[6] = {
        gp::StringView("PointClampedSampler"),     gp::StringView("PointWrappedSampler"),
        gp::StringView("BilinearClampedSampler"),  gp::StringView("BilinearWrappedSampler"),
        gp::StringView("TrilinearClampedSampler"), gp::StringView("TrilinearWrappedSampler")
    };

    for (gp::UInt8 i = 0u; i < 6u; ++i)
    {
        if (name == kGlobalSamplerNames[i])
        {
            outSamplerType = i;
            return true;
        }
    }
    return false;
}

/// @brief Splits an HLSL semantic string such as `"TEXCOORD2"` into `("TEXCOORD", 2)`.
/// @param[in] rawSemantic Full semantic string from SPIRV-Reflect.
/// @param[out] outBaseName Base semantic prefix.
/// @param[out] outIndex Trailing numeric index (`0` if absent).
void splitSemantic(const gp::StringView rawSemantic, gp::String& outBaseName, gp::UInt32& outIndex) noexcept
{
    gp::USize splitPos = rawSemantic.size();
    while ((splitPos > 0u) && (rawSemantic[splitPos - 1u] >= '0') && (rawSemantic[splitPos - 1u] <= '9'))
    {
        --splitPos;
    }

    outBaseName = gp::String(gp::StringView(rawSemantic.data(), splitPos));
    outIndex = 0u;
    for (gp::USize i = splitPos; i < rawSemantic.size(); ++i)
    {
        outIndex = (outIndex * 10u) + static_cast<gp::UInt32>(rawSemantic[i] - '0');
    }
}

}   // namespace

bool SpirvReflector::reflect(
    gp::Vector<gp::UInt32>& ioSpirvWords,
    const rhi::shader::ShaderFrequency frequency,
    const gp::StringView entryPointName,
    const gp::StringView debugName,
    const ShaderCompileFlags compileFlags,
    ShaderReflectionData& outReflection,
    GpvsShaderHeader& outHeader
) noexcept
{
    outReflection = ShaderReflectionData{};
    outHeader = GpvsShaderHeader{};

    if ((ioSpirvWords.size() < 5u) || (ioSpirvWords[0u] != kSpirvMagicWord))
    {
        return false;
    }

    SpvReflectShaderModule module{};
    const SpvReflectResult createResult = spvReflectCreateShaderModule2(
        SPV_REFLECT_MODULE_FLAG_NO_COPY, ioSpirvWords.size() * sizeof(gp::UInt32), ioSpirvWords.data(), &module
    );
    if (createResult != SPV_REFLECT_RESULT_SUCCESS)
    {
        GP_LOG_ERROR(
            LogShaderCVulkan,
            "SPIRV-Reflect failed to parse SPIR-V module (code {}).",
            static_cast<gp::Int32>(createResult)
        );
        return false;
    }

    outReflection.frequency = frequency;
    outReflection.entryPointName = gp::String(entryPointName);
    outReflection.debugName = debugName.isEmpty() ? gp::String(entryPointName) : gp::String(debugName);
    outHeader.debugName = outReflection.debugName;

    // Extract compute/mesh/amplification workgroup dimensions from the entry point.
    if (module.entry_point_count > 0u)
    {
        const SpvReflectEntryPoint& ep = module.entry_points[0u];
        outReflection.threadGroupSize = { ep.local_size.x, ep.local_size.y, ep.local_size.z };
    }

    // Enumerate descriptor bindings and sort by (set, binding) for deterministic `GpvsShaderHeader::bindings` order.
    gp::UInt32 bindingCount = 0u;
    if (spvReflectEnumerateDescriptorBindings(&module, &bindingCount, nullptr) == SPV_REFLECT_RESULT_SUCCESS &&
        (bindingCount > 0u))
    {
        gp::Vector<SpvReflectDescriptorBinding*> rawBindings{};
        rawBindings.resize(bindingCount, nullptr);
        if (spvReflectEnumerateDescriptorBindings(&module, &bindingCount, rawBindings.data()) ==
            SPV_REFLECT_RESULT_SUCCESS)
        {
            // Canonical UB-first ordering matching `rhi/vulkan::VulkanDescriptorSetsLayoutInfo`:
            // Tier 0: `$Globals` packed globals UB (binding 0)
            // Tier 1: All other Uniform Buffers (`[0 .. numBoundUniformBuffers - 1]`)
            // Tier 2: All non-UB descriptors (`[numBoundUniformBuffers .. N - 1]`)
            std::stable_sort(
                rawBindings.begin(),
                rawBindings.end(),
                [](const SpvReflectDescriptorBinding* const lhs,
                   const SpvReflectDescriptorBinding* const rhs) noexcept -> bool
            {
                if (lhs->set != rhs->set)
                {
                    return lhs->set < rhs->set;
                }

                const auto getTier = [](const SpvReflectDescriptorBinding* const b) noexcept -> gp::UInt32
                {
                    const bool isUb = (b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER) ||
                                      (b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
                    if (!isUb)
                    {
                        return 2u;
                    }
                    if ((b->name != nullptr) && (gp::StringView(b->name) == gp::StringView("$Globals")))
                    {
                        return 0u;
                    }
                    return 1u;
                };

                const gp::UInt32 lhsTier = getTier(lhs);
                const gp::UInt32 rhsTier = getTier(rhs);
                if (lhsTier != rhsTier)
                {
                    return lhsTier < rhsTier;
                }
                return lhs->binding < rhs->binding;
            }
            );

            gp::Vector<gp::UInt32> remapSpirvIds{};
            gp::Vector<gp::UInt32> remapNewBindings{};
            remapSpirvIds.reserve(rawBindings.size());
            remapNewBindings.reserve(rawBindings.size());

            for (const SpvReflectDescriptorBinding* const raw: rawBindings)
            {
                // Heap arrays keep their declared binding and are not part of the per-stage set layout.
                if ((raw == nullptr) || (raw->set == VulkanShaderFormat::kBindlessDescriptorSet))
                {
                    continue;
                }

                const gp::UInt32 slotIndex = static_cast<gp::UInt32>(outHeader.bindings.size());
                remapSpirvIds.pushBack(raw->spirv_id);
                remapNewBindings.pushBack(slotIndex);

                const gp::StringView bindingName(raw->name != nullptr ? raw->name : "");
                ReflectedBindingClass bindingClass = ReflectedBindingClass::Unknown;
                rhi::shader::ShaderCodeResourceBindingType rhiType =
                    rhi::shader::ShaderCodeResourceBindingType::Invalid;
                mapDescriptorClassAndRhiType(*raw, bindingClass, rhiType);

                ReflectedResourceBinding reflectedBinding{};
                reflectedBinding.name = gp::String(bindingName);
                reflectedBinding.bindingClass = bindingClass;
                reflectedBinding.rhiBindingType = rhiType;
                reflectedBinding.set = raw->set;
                reflectedBinding.binding = slotIndex;
                reflectedBinding.arrayCount = (raw->count > 0u) ? raw->count : 1u;
                reflectedBinding.elementStride = raw->block.array.stride;
                reflectedBinding.isBindless = (raw->count == 0u);
                outReflection.bindings.pushBack(reflectedBinding);

                GpvsBindingInfo vkBinding{};
                vkBinding.descriptorType = mapToVkDescriptorType(raw->descriptor_type);
                vkBinding.debugName = gp::String(bindingName);
                outHeader.bindings.pushBack(std::move(vkBinding));

                // Uniform buffers (named `cbuffer` or `$Globals`)
                if (bindingClass == ReflectedBindingClass::UniformBuffer)
                {
                    ReflectedUniformBuffer ub{};
                    ub.name = gp::String(bindingName);
                    ub.set = raw->set;
                    ub.binding = slotIndex;
                    ub.byteSize = (raw->block.padded_size > 0u) ? raw->block.padded_size : raw->block.size;
                    ub.isPackedGlobals = (bindingName == gp::StringView("$Globals"));
                    extractBlockMembers(raw->block, gp::StringView{}, ub.members);

                    rhi::resource::UniformBufferLayoutDesc ubDesc{};
                    if (ShaderReflectionBridge::buildUniformBufferLayoutDesc(ub, ubDesc))
                    {
                        ub.layoutHash = ubDesc.hash;
                    }

                    if (ub.isPackedGlobals)
                    {
                        outHeader.packedGlobalsSize = ub.byteSize;
                    }

                    GpvsUniformBufferInfo vkUb{};
                    vkUb.layoutHash = ub.layoutHash;
                    vkUb.staticSlot = ub.staticSlot;
                    vkUb.hasResources = ub.hasResources ? 1u : 0u;
                    vkUb.bindlessCBIndex = 0u;
                    outHeader.uniformBufferInfos.pushBack(vkUb);
                    ++outHeader.numBoundUniformBuffers;

                    outReflection.validationUBSizes.pushBack(
                        rhi::shader::ShaderCodeValidationUBSize{ static_cast<gp::UInt16>(slotIndex), ub.byteSize }
                    );
                    outReflection.uniformBuffers.pushBack(std::move(ub));
                }
                else if (bindingClass == ReflectedBindingClass::InputAttachment)
                {
                    if (slotIndex <= 0xFFu)
                    {
                        const gp::UInt8 attType = static_cast<gp::UInt8>(
                            (raw->input_attachment_index < 8u) ? (raw->input_attachment_index + 1u) : 0u
                        );
                        outHeader.inputAttachmentInfos.pushBack(
                            GpvsInputAttachmentInfo{ static_cast<gp::UInt8>(slotIndex), attType }
                        );
                        outHeader.inputAttachmentsMask |= (1u << attType);
                    }
                }
                else if (bindingClass == ReflectedBindingClass::Sampler)
                {
                    gp::UInt8 globalSamplerType = 0u;
                    if ((slotIndex <= 0xFFu) && tryMatchGlobalSampler(bindingName, globalSamplerType))
                    {
                        outHeader.globalSamplerInfos.pushBack(
                            GpvsGlobalSamplerInfo{ static_cast<gp::UInt8>(slotIndex), globalSamplerType }
                        );
                    }
                }

                // Populate RHI validation tables for SRVs, UAVs, and structured buffer strides.
                if (rhi::shader::isResourceBindingTypeSRV(rhiType))
                {
                    outReflection.validationSRVTypes.pushBack(
                        rhi::shader::ShaderCodeValidationType{ static_cast<gp::UInt16>(slotIndex), rhiType }
                    );
                }
                else if (
                    (bindingClass == ReflectedBindingClass::StorageBuffer) ||
                    (bindingClass == ReflectedBindingClass::StorageTexture)
                )
                {
                    outReflection.validationUAVTypes.pushBack(
                        rhi::shader::ShaderCodeValidationType{ static_cast<gp::UInt16>(slotIndex), rhiType }
                    );
                }
                if (raw->block.array.stride > 0u)
                {
                    outReflection.validationStrides.pushBack(
                        rhi::shader::ShaderCodeValidationStride{ static_cast<gp::UInt16>(slotIndex),
                                                                 static_cast<gp::UInt16>(raw->block.array.stride) }
                    );
                }
            }

            // Patch SPIR-V `OpDecorate <id> Binding` in place to match the canonical compacted slots.
            SpirvEntryPointPatcher::patchBindings(
                ioSpirvWords,
                gp::ConstVectorView<gp::UInt32>(remapSpirvIds),
                gp::ConstVectorView<gp::UInt32>(remapNewBindings)
            );
        }
    }

    // Enumerate push constant blocks.
    gp::UInt32 pushCount = 0u;
    if (spvReflectEnumeratePushConstantBlocks(&module, &pushCount, nullptr) == SPV_REFLECT_RESULT_SUCCESS &&
        (pushCount > 0u))
    {
        gp::Vector<SpvReflectBlockVariable*> rawPush{};
        rawPush.resize(pushCount, nullptr);
        if (spvReflectEnumeratePushConstantBlocks(&module, &pushCount, rawPush.data()) == SPV_REFLECT_RESULT_SUCCESS)
        {
            for (const SpvReflectBlockVariable* const block: rawPush)
            {
                if (block == nullptr)
                {
                    continue;
                }
                ReflectedPushConstantRange pc{};
                pc.name = gp::String(block->name != nullptr ? block->name : "PushConstants");
                pc.byteOffset = block->absolute_offset;
                pc.byteSize = (block->padded_size > 0u) ? block->padded_size : block->size;
                extractBlockMembers(*block, gp::StringView{}, pc.members);
                outReflection.pushConstants.pushBack(std::move(pc));
            }
        }
    }

    // Enumerate stage inputs (skipping built-ins like SV_VertexID / SV_Position).
    gp::UInt32 inputCount = 0u;
    if (spvReflectEnumerateInputVariables(&module, &inputCount, nullptr) == SPV_REFLECT_RESULT_SUCCESS &&
        (inputCount > 0u))
    {
        gp::Vector<SpvReflectInterfaceVariable*> rawInputs{};
        rawInputs.resize(inputCount, nullptr);
        if (spvReflectEnumerateInputVariables(&module, &inputCount, rawInputs.data()) == SPV_REFLECT_RESULT_SUCCESS)
        {
            for (const SpvReflectInterfaceVariable* const var: rawInputs)
            {
                if ((var == nullptr) || ((var->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0u))
                {
                    continue;
                }
                ReflectedStageVariable stageVar{};
                stageVar.name = gp::String(var->name != nullptr ? var->name : "");
                if (var->semantic != nullptr)
                {
                    splitSemantic(gp::StringView(var->semantic), stageVar.semanticName, stageVar.semanticIndex);
                }
                stageVar.location = var->location;
                stageVar.scalarType = mapScalarType(var->type_description);
                const gp::UInt32 vecCount = (var->type_description != nullptr)
                                                ? var->type_description->traits.numeric.vector.component_count
                                                : 1u;
                stageVar.vectorSize = (vecCount > 0u) ? static_cast<gp::UInt8>(vecCount) : 1u;
                outReflection.stageInputs.pushBack(std::move(stageVar));
            }
        }
    }

    // Enumerate stage outputs (skipping built-ins).
    gp::UInt32 outputCount = 0u;
    if (spvReflectEnumerateOutputVariables(&module, &outputCount, nullptr) == SPV_REFLECT_RESULT_SUCCESS &&
        (outputCount > 0u))
    {
        gp::Vector<SpvReflectInterfaceVariable*> rawOutputs{};
        rawOutputs.resize(outputCount, nullptr);
        if (spvReflectEnumerateOutputVariables(&module, &outputCount, rawOutputs.data()) == SPV_REFLECT_RESULT_SUCCESS)
        {
            for (const SpvReflectInterfaceVariable* const var: rawOutputs)
            {
                if ((var == nullptr) || ((var->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0u))
                {
                    continue;
                }
                ReflectedStageVariable stageVar{};
                stageVar.name = gp::String(var->name != nullptr ? var->name : "");
                if (var->semantic != nullptr)
                {
                    splitSemantic(gp::StringView(var->semantic), stageVar.semanticName, stageVar.semanticIndex);
                }
                stageVar.location = var->location;
                stageVar.scalarType = mapScalarType(var->type_description);
                const gp::UInt32 vecCount = (var->type_description != nullptr)
                                                ? var->type_description->traits.numeric.vector.component_count
                                                : 1u;
                stageVar.vectorSize = (vecCount > 0u) ? static_cast<gp::UInt8>(vecCount) : 1u;
                outReflection.stageOutputs.pushBack(std::move(stageVar));
            }
        }
    }

    outHeader.inOutMask = outReflection.computeInOutLocationMask();

    // Propagate bindless usage flags into `VulkanShaderHeader::usageFlags`.
    if (hasShaderCompileFlag(compileFlags, ShaderCompileFlags::BindlessResources))
    {
        outHeader.usageFlags |= 0x04u;
    }
    if (hasShaderCompileFlag(compileFlags, ShaderCompileFlags::BindlessSamplers))
    {
        outHeader.usageFlags |= 0x08u;
    }

    spvReflectDestroyShaderModule(&module);
    return true;
}

}   // namespace gp::shaderc::vulkan
