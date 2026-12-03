// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "resources/UniformBufferEnums.hpp"
#include "RHIDefinitions.hpp"
#include "shaders/ShaderForward.hpp"
#include "shaders/ShaderTypes.hpp"

namespace gp::shaderc::vulkan
{

/// @brief Magic number matching `rhi::vulkan::kVulkanShaderCodeMagic` (`'GPVS'` in little-endian).
inline constexpr gp::UInt32 kGpvsBlobMagic = 0x53565047u;

/// @brief Wire-format version matching `rhi::vulkan::kVulkanShaderCodeVersion`.
inline constexpr gp::UInt32 kGpvsBlobVersion = 1u;

/// @brief Standard SPIR-V magic word (`0x07230203`).
inline constexpr gp::UInt32 kSpirvMagicWord = 0x07230203u;

/// @brief Raw `VkDescriptorType` numeric constants mirrored without pulling `<vulkan.h>` into `shaderc/vulkan`.
namespace vk_descriptor_type
{
inline constexpr gp::UInt32 kSampler = 0u;
inline constexpr gp::UInt32 kCombinedImageSampler = 1u;
inline constexpr gp::UInt32 kSampledImage = 2u;
inline constexpr gp::UInt32 kStorageImage = 3u;
inline constexpr gp::UInt32 kUniformTexelBuffer = 4u;
inline constexpr gp::UInt32 kStorageTexelBuffer = 5u;
inline constexpr gp::UInt32 kUniformBuffer = 6u;
inline constexpr gp::UInt32 kStorageBuffer = 7u;
inline constexpr gp::UInt32 kUniformBufferDynamic = 8u;
inline constexpr gp::UInt32 kStorageBufferDynamic = 9u;
inline constexpr gp::UInt32 kInputAttachment = 10u;
inline constexpr gp::UInt32 kAccelerationStructureKHR = 1000150000u;
}   // namespace vk_descriptor_type

/// @brief Wire-compatible binding entry serialized into `VulkanShaderHeader::bindings`.
struct GpvsBindingInfo
{
    gp::UInt32 descriptorType{ 0u };
    gp::String debugName{};
};

/// @brief Wire-compatible uniform buffer entry serialized into `VulkanShaderHeader::uniformBufferInfos`.
struct GpvsUniformBufferInfo
{
    gp::UInt32 layoutHash{ 0u };
    rhi::resource::UniformBufferStaticSlot staticSlot{ rhi::kMaxUniformBufferStaticSlots };
    gp::UInt8 hasResources{ 0u };
    gp::UInt8 bindlessCBIndex{ 0u };
};

/// @brief Wire-compatible input attachment entry serialized into `VulkanShaderHeader::inputAttachmentInfos`.
struct GpvsInputAttachmentInfo
{
    gp::UInt8 bindingIndex{ 0u };
    gp::UInt8 attachmentType{ 0u };
};

/// @brief Wire-compatible global immutable sampler entry serialized into `VulkanShaderHeader::globalSamplerInfos`.
struct GpvsGlobalSamplerInfo
{
    gp::UInt8 bindingIndex{ 0u };
    gp::UInt8 samplerType{ 0u };
};

/// @brief Wire-compatible specialization constant entry serialized into `VulkanShaderHeader`.
struct GpvsSpecializationConstant
{
    gp::UInt32 constantId{ 0u };
    gp::UInt32 defaultValue{ 0u };
};

/// @brief Complete wire-compatible Vulkan shader header payload serialized in front of SPIR-V bytecode.
struct GpvsShaderHeader
{
    gp::Vector<GpvsBindingInfo> bindings{};
    gp::Vector<GpvsUniformBufferInfo> uniformBufferInfos{};
    gp::Vector<GpvsInputAttachmentInfo> inputAttachmentInfos{};
    gp::Vector<GpvsGlobalSamplerInfo> globalSamplerInfos{};
    gp::UInt32 numBoundUniformBuffers{ 0u };
    gp::UInt32 packedGlobalsSize{ 0u };
    gp::UInt32 inputAttachmentsMask{ 0u };
    gp::UInt32 inOutMask{ 0u };
    gp::UInt32 rayTracingPayloadType{ 0u };
    gp::UInt32 rayTracingPayloadSize{ 0u };
    gp::Vector<GpvsSpecializationConstant> specializationValues{};
    gp::Vector<rhi::shader::ShaderSpecializationExclusion> specializationExclusions{};
    rhi::shader::ShaderHash codeHash{};
    gp::UInt32 spirvCRC{ 0u };
    gp::UInt8 waveSize{ 0u };
    gp::UInt8 usageFlags{ 0u };
    gp::UInt8 rayGroupAnyHit{ 0u };
    gp::UInt8 rayGroupIntersection{ 0u };
    gp::String debugName{};
};

/// @brief Complete `GPVS` v1 shader package ready for binary serialization.
struct GpvsShaderBlob
{
    GpvsShaderHeader header{};
    rhi::shader::ShaderResourceTable resourceTable{};
    gp::Vector<gp::UInt32> spirv{};
};

}   // namespace gp::shaderc::vulkan
