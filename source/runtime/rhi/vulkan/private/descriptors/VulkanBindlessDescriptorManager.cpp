// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "descriptors/VulkanBindlessDescriptorManager.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "device/VulkanDevice.hpp"
#include "loader/VulkanCommandWrappers.hpp"
#include "logging/LogMacros.hpp"
#include "memory/VulkanDeferredDeletionQueue.hpp"
#include "threading/sync/UniqueLock.hpp"
#include "utils/VulkanResult.hpp"
#include "VulkanCommon.hpp"
#include "VulkanConfiguration.hpp"

namespace gp::rhi::vulkan
{

namespace
{

/// @brief Number of heap bindings.
constexpr gp::USize kBindingCount = static_cast<gp::USize>(VulkanBindlessDescriptorManager::Binding::Count);

/// @brief Slots per binding.
/// @details Sized for an editor-scale scene and kept well under the 500k per-stage update-after-bind resource minimum
///          that every descriptor-indexing device guarantees.
constexpr gp::Array<gp::UInt32, kBindingCount> kCapacities{ 2048u, 65536u, 16384u, 16384u, 16384u, 65536u, 1024u };

/// @brief Vulkan descriptor type stored by each binding.
constexpr gp::Array<VkDescriptorType, kBindingCount> kDescriptorTypes{
    VK_DESCRIPTOR_TYPE_SAMPLER,
    VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
};

}   // namespace

VulkanBindlessDescriptorManager::VulkanBindlessDescriptorManager(
    VulkanDevice& device, VulkanDeferredDeletionQueue* const deferredDeletionQueue
) noexcept
    : m_device(device)
    , m_deferredDeletionQueue(deferredDeletionQueue)
{}

VulkanBindlessDescriptorManager::~VulkanBindlessDescriptorManager() noexcept
{
    destroy();
}

bool VulkanBindlessDescriptorManager::initialize() noexcept
{
    if (isEnabled())
    {
        return true;
    }
    if ((m_device.getHandle() == VK_NULL_HANDLE) || (dynamic_api::vkCreateDescriptorSetLayout == nullptr))
    {
        return false;
    }
    if (m_device.getOptionalExtensions().hasEXTDescriptorIndexing == 0u)
    {
        GP_LOG_WARNING(LogVulkanRHI, "Bindless heap disabled: the device lacks the descriptor indexing features.");
        return false;
    }
    if (m_device.getLimits().maxBoundDescriptorSets <= kSetIndex)
    {
        GP_LOG_WARNING(
            LogVulkanRHI,
            "Bindless heap disabled: the device binds {} descriptor sets, the heap needs set {}.",
            m_device.getLimits().maxBoundDescriptorSets,
            kSetIndex
        );
        return false;
    }

    const VkDevice device = m_device.getHandle();
    const OptionalVulkanDeviceExtensions& optionalExtensions = m_device.getOptionalExtensions();
    VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;
    if (optionalExtensions.hasEXTMeshShader != 0u)
    {
        stages |= VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT;
    }
    if (optionalExtensions.hasRayTracingPipeline != 0u)
    {
        stages |= VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                  VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                  VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR;
    }

    const VkDescriptorBindingFlags bindingFlags = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                                  VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                                                  VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;

    gp::Array<gp::UInt32, kBindingCount> capacities = kCapacities;
    const bool hasAccelerationStructure = (optionalExtensions.hasAccelerationStructure != 0u);
    const gp::USize asIndex = static_cast<gp::USize>(Binding::AccelerationStructure);
    if (hasAccelerationStructure)
    {
        const VkPhysicalDeviceAccelerationStructurePropertiesKHR& asProps =
            m_device.getOptionalExtensionProperties().accelerationStructureProps;
        if ((asProps.maxDescriptorSetUpdateAfterBindAccelerationStructures > 0u) &&
            (asProps.maxDescriptorSetUpdateAfterBindAccelerationStructures < capacities[asIndex]))
        {
            capacities[asIndex] = asProps.maxDescriptorSetUpdateAfterBindAccelerationStructures;
        }
        if ((asProps.maxPerStageDescriptorUpdateAfterBindAccelerationStructures > 0u) &&
            (asProps.maxPerStageDescriptorUpdateAfterBindAccelerationStructures < capacities[asIndex]))
        {
            capacities[asIndex] = asProps.maxPerStageDescriptorUpdateAfterBindAccelerationStructures;
        }
    }
    else
    {
        capacities[asIndex] = 0u;
    }

    const gp::USize activeBindingCount = hasAccelerationStructure ? kBindingCount : (kBindingCount - 1u);
    gp::Array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
    gp::Array<VkDescriptorBindingFlags, kBindingCount> flags{};
    gp::Array<VkDescriptorPoolSize, kBindingCount> poolSizes{};
    for (gp::USize index = 0u; index < activeBindingCount; ++index)
    {
        bindings[index].binding = static_cast<gp::UInt32>(index);
        bindings[index].descriptorType = kDescriptorTypes[index];
        bindings[index].descriptorCount = capacities[index];
        bindings[index].stageFlags = stages;
        flags[index] = bindingFlags;
        poolSizes[index].type = kDescriptorTypes[index];
        poolSizes[index].descriptorCount = capacities[index];
    }

    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo;
    zeroVulkanStruct(flagsInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    flagsInfo.bindingCount = static_cast<gp::UInt32>(activeBindingCount);
    flagsInfo.pBindingFlags = flags.data();

    VkDescriptorSetLayoutCreateInfo layoutInfo;
    zeroVulkanStruct(layoutInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    layoutInfo.pNext = &flagsInfo;
    layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layoutInfo.bindingCount = static_cast<gp::UInt32>(activeBindingCount);
    layoutInfo.pBindings = bindings.data();

    VkDescriptorSetLayoutCreateInfo emptyInfo;
    zeroVulkanStruct(emptyInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);

    VkDescriptorPoolCreateInfo poolInfo;
    zeroVulkanStruct(poolInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    poolInfo.maxSets = 1u;
    poolInfo.poolSizeCount = static_cast<gp::UInt32>(activeBindingCount);
    poolInfo.pPoolSizes = poolSizes.data();

    VkResult result = vkCreateDescriptorSetLayout(device, &layoutInfo, GP_VULKAN_CPU_ALLOCATOR, &m_setLayout);
    if (result == VK_SUCCESS)
    {
        result = vkCreateDescriptorSetLayout(device, &emptyInfo, GP_VULKAN_CPU_ALLOCATOR, &m_emptySetLayout);
    }
    if (result == VK_SUCCESS)
    {
        result = vkCreateDescriptorPool(device, &poolInfo, GP_VULKAN_CPU_ALLOCATOR, &m_pool);
    }
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (result == VK_SUCCESS)
    {
        VkDescriptorSetAllocateInfo allocateInfo;
        zeroVulkanStruct(allocateInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        allocateInfo.descriptorPool = m_pool;
        allocateInfo.descriptorSetCount = 1u;
        allocateInfo.pSetLayouts = &m_setLayout;
        result = vkAllocateDescriptorSets(device, &allocateInfo, &set);
    }
    if (result != VK_SUCCESS)
    {
        GP_LOG_ERROR(LogVulkanRHI, "Bindless heap creation failed with {}.", vulkanResultToString(result));
        destroy();
        return false;
    }

    for (gp::USize index = 0u; index < activeBindingCount; ++index)
    {
        m_allocators[index].init(capacities[index]);
    }
    m_activeCapacities = capacities;
    m_supportsAccelerationStructure = hasAccelerationStructure;
    m_set = set;
    return true;
}

gp::UInt32 VulkanBindlessDescriptorManager::getActiveCapacity(const Binding binding) const noexcept
{
    if (!isEnabled() || (binding == Binding::Count))
    {
        return 0u;
    }
    return m_activeCapacities[static_cast<gp::USize>(binding)];
}

view::DescriptorHandle VulkanBindlessDescriptorManager::allocate(const view::DescriptorType type) noexcept
{
    const Binding binding = getBinding(type);
    if (!isEnabled() || (binding == Binding::Count))
    {
        return view::DescriptorHandle{};
    }
    if ((binding == Binding::AccelerationStructure) && !m_supportsAccelerationStructure)
    {
        return view::DescriptorHandle{};
    }

    const view::DescriptorHandle handle = m_allocators[static_cast<gp::USize>(binding)].allocate(type);
    if (!handle.isValid())
    {
        GP_LOG_ERROR(
            LogVulkanRHI,
            "Bindless heap binding {} is full ({} slots).",
            static_cast<gp::UInt32>(binding),
            getActiveCapacity(binding)
        );
    }
    return handle;
}

void VulkanBindlessDescriptorManager::free(const view::DescriptorHandle handle) noexcept
{
    const Binding binding = getBinding(handle.getType());
    if (!handle.isValid() || (binding == Binding::Count))
    {
        return;
    }

    allocator::DescriptorAllocator* const slotAllocator = &m_allocators[static_cast<gp::USize>(binding)];
    if (m_deferredDeletionQueue == nullptr)
    {
        slotAllocator->free(handle);
        return;
    }
    // In-flight command buffers may still index the slot; recycle it once they retire.
    m_deferredDeletionQueue->enqueueFunc(
        [slotAllocator, handle](VulkanDevice&) -> void
    {
        slotAllocator->free(handle);
    }
    );
}

void VulkanBindlessDescriptorManager::updateSampler(
    const view::DescriptorHandle handle, const VkSampler sampler
) noexcept
{
    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler = sampler;
    write(handle, &imageInfo, nullptr, nullptr);
}

void VulkanBindlessDescriptorManager::updateImage(
    const view::DescriptorHandle handle, const VkImageView imageView, const VkImageLayout layout
) noexcept
{
    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageView = imageView;
    imageInfo.imageLayout = layout;
    write(handle, &imageInfo, nullptr, nullptr);
}

void VulkanBindlessDescriptorManager::updateTexelBuffer(
    const view::DescriptorHandle handle, const VkBufferView bufferView
) noexcept
{
    write(handle, nullptr, nullptr, &bufferView);
}

void VulkanBindlessDescriptorManager::updateBuffer(
    const view::DescriptorHandle handle, const VkBuffer buffer, const VkDeviceSize offset, const VkDeviceSize range
) noexcept
{
    VkDescriptorBufferInfo bufferInfo{};
    bufferInfo.buffer = buffer;
    bufferInfo.offset = offset;
    bufferInfo.range = range;
    write(handle, nullptr, &bufferInfo, nullptr);
}

void VulkanBindlessDescriptorManager::updateAccelerationStructure(
    const view::DescriptorHandle handle, const VkAccelerationStructureKHR accelerationStructure
) noexcept
{
    if (!m_supportsAccelerationStructure || (accelerationStructure == VK_NULL_HANDLE))
    {
        return;
    }

    VkWriteDescriptorSetAccelerationStructureKHR asWrite;
    zeroVulkanStruct(asWrite, VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR);
    asWrite.accelerationStructureCount = 1u;
    asWrite.pAccelerationStructures = &accelerationStructure;
    write(handle, nullptr, nullptr, nullptr, &asWrite);
}

void VulkanBindlessDescriptorManager::bind(
    const VkCommandBuffer commandBuffer, const VkPipelineBindPoint bindPoint, const VkPipelineLayout pipelineLayout
) const noexcept
{
    if (!isEnabled() || (pipelineLayout == VK_NULL_HANDLE))
    {
        return;
    }
    vkCmdBindDescriptorSets(commandBuffer, bindPoint, pipelineLayout, kSetIndex, 1u, &m_set, 0u, nullptr);
}

gp::UInt32 VulkanBindlessDescriptorManager::getCapacity(const Binding binding) noexcept
{
    return (binding == Binding::Count) ? 0u : kCapacities[static_cast<gp::USize>(binding)];
}

VulkanBindlessDescriptorManager::Binding
    VulkanBindlessDescriptorManager::getBinding(const view::DescriptorType type) noexcept
{
    switch (type)
    {
    case view::DescriptorType::Sampler:
        return Binding::Sampler;
    case view::DescriptorType::TextureSRV:
        return Binding::SampledImage;
    case view::DescriptorType::TextureUAV:
        return Binding::StorageImage;
    case view::DescriptorType::TypedBufferSRV:
        return Binding::UniformTexelBuffer;
    case view::DescriptorType::TypedBufferUAV:
        return Binding::StorageTexelBuffer;
    case view::DescriptorType::BufferSRV:
    case view::DescriptorType::BufferUAV:
        return Binding::StorageBuffer;
    case view::DescriptorType::AccelerationStructure:
        return Binding::AccelerationStructure;
    default:
        break;
    }
    return Binding::Count;
}

VkImageLayout VulkanBindlessDescriptorManager::getImageLayout(
    const view::DescriptorType type, const VkImageAspectFlags aspectFlags, const VulkanDevice& device
) noexcept
{
    if (type == view::DescriptorType::TextureUAV)
    {
        return VK_IMAGE_LAYOUT_GENERAL;
    }
    if ((aspectFlags & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0u)
    {
        return device.supportsParallelRendering() ? VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL
                                                  : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    }
    return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void VulkanBindlessDescriptorManager::write(
    const view::DescriptorHandle handle,
    const VkDescriptorImageInfo* const imageInfo,
    const VkDescriptorBufferInfo* const bufferInfo,
    const VkBufferView* const texelBufferView,
    const void* const pNext
) noexcept
{
    const Binding binding = getBinding(handle.getType());
    if (!isEnabled() || !handle.isValid() || (binding == Binding::Count))
    {
        return;
    }
    if ((binding == Binding::AccelerationStructure) && !m_supportsAccelerationStructure)
    {
        return;
    }

    VkWriteDescriptorSet descriptorWrite;
    zeroVulkanStruct(descriptorWrite, VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    descriptorWrite.pNext = pNext;
    descriptorWrite.dstSet = m_set;
    descriptorWrite.dstBinding = static_cast<gp::UInt32>(binding);
    descriptorWrite.dstArrayElement = handle.getIndex();
    descriptorWrite.descriptorCount = 1u;
    descriptorWrite.descriptorType = kDescriptorTypes[static_cast<gp::USize>(binding)];
    descriptorWrite.pImageInfo = imageInfo;
    descriptorWrite.pBufferInfo = bufferInfo;
    descriptorWrite.pTexelBufferView = texelBufferView;

    // Update-after-bind lets this race with recording, but not with another write to the same set.
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_writeMutex);
    vkUpdateDescriptorSets(m_device.getHandle(), 1u, &descriptorWrite, 0u, nullptr);
}

void VulkanBindlessDescriptorManager::destroy() noexcept
{
    const VkDevice device = m_device.getHandle();
    if (device != VK_NULL_HANDLE)
    {
        // Destroying the pool frees its set.
        if (m_pool != VK_NULL_HANDLE)
        {
            vkDestroyDescriptorPool(device, m_pool, GP_VULKAN_CPU_ALLOCATOR);
        }
        if (m_emptySetLayout != VK_NULL_HANDLE)
        {
            vkDestroyDescriptorSetLayout(device, m_emptySetLayout, GP_VULKAN_CPU_ALLOCATOR);
        }
        if (m_setLayout != VK_NULL_HANDLE)
        {
            vkDestroyDescriptorSetLayout(device, m_setLayout, GP_VULKAN_CPU_ALLOCATOR);
        }
    }
    m_pool = VK_NULL_HANDLE;
    m_emptySetLayout = VK_NULL_HANDLE;
    m_setLayout = VK_NULL_HANDLE;
    m_set = VK_NULL_HANDLE;
    m_supportsAccelerationStructure = false;
    m_activeCapacities = {};
}

}   // namespace gp::rhi::vulkan
