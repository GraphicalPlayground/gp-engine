// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "memory/VulkanTransientResourceAllocator.hpp"
#include "device/VulkanDevice.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "loader/VulkanCommandWrappers.hpp"
#include "logging/LogMacros.hpp"
#include "memory/VulkanDeferredDeletionQueue.hpp"
#include "memory/VulkanDeviceMemory.hpp"
#include "memory/VulkanMemoryManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureEnums.hpp"
#include "resources/VulkanBuffer.hpp"
#include "resources/VulkanBufferUsage.hpp"
#include "resources/VulkanTexture.hpp"
#include "resources/VulkanTextureUsage.hpp"
#include "sync/SyncEnums.hpp"
#include "VulkanConfiguration.hpp"

namespace gp::rhi::vulkan
{

VulkanTransientResourceAllocator::VulkanTransientResourceAllocator(const VulkanResourceServices& services) noexcept
    : m_services(services)
{
    GP_CHECKF(m_services.isValid(), "VulkanTransientResourceAllocator requires a device and a memory manager.");
}

VulkanTransientResourceAllocator::~VulkanTransientResourceAllocator() noexcept
{
    for (VulkanDeviceMemoryAllocation* heap: m_heaps)
    {
        if (heap == nullptr)
        {
            continue;
        }
        // Images bound to the heap may still be in flight: free the memory on the timeline their deletions use.
        if (m_services.deferredDeletionQueue != nullptr)
        {
            m_services.deferredDeletionQueue->enqueueDeviceAllocation(heap);
        }
        else
        {
            m_services.memoryManager->getDeviceMemoryManager().free(heap);
        }
    }
}

gp::UInt64 VulkanTransientResourceAllocator::getHeapSize() const noexcept
{
    return kDefaultHeapSize;
}

gp::UInt32 VulkanTransientResourceAllocator::getHeapCount() const noexcept
{
    return static_cast<gp::UInt32>(m_heaps.size());
}

allocator::TransientAllocationRequirements
    VulkanTransientResourceAllocator::getTextureRequirements(const resource::TextureCreateDesc& createDesc) noexcept
{
    VkMemoryRequirements requirements{};
    if (!queryImageRequirements(createDesc, requirements))
    {
        return allocator::TransientAllocationRequirements{};
    }
    return allocator::TransientAllocationRequirements{ requirements.size, requirements.alignment };
}

resource::TextureRef VulkanTransientResourceAllocator::createTexture(
    const resource::TextureCreateDesc& createDesc, const gp::UInt32 heapIndex, const gp::UInt64 offset
) noexcept
{
    VkMemoryRequirements requirements{};
    if (!queryImageRequirements(createDesc, requirements))
    {
        return resource::TextureRef{};
    }
    VulkanDeviceMemoryAllocation* const heap = acquirePlacement(createDesc.debugName, requirements, heapIndex, offset);
    if (heap == nullptr)
    {
        return resource::TextureRef{};
    }

    resource::TextureCreateDesc transientDesc = createDesc;
    transientDesc.flags |= resource::TextureCreateFlags::Transient;
    transientDesc.initialState = sync::ResourceAccess::Discard;

    const resource::TextureRef texture(new VulkanTexture(m_services, transientDesc, heap->getHandle(), offset));
    if (static_cast<const VulkanTexture*>(texture.get())->getImage() == VK_NULL_HANDLE)
    {
        return resource::TextureRef{};
    }
    return texture;
}

allocator::TransientAllocationRequirements
    VulkanTransientResourceAllocator::getBufferRequirements(const resource::BufferCreateDesc& createDesc) noexcept
{
    VkMemoryRequirements requirements{};
    if (!queryBufferRequirements(createDesc, requirements))
    {
        return allocator::TransientAllocationRequirements{};
    }
    return allocator::TransientAllocationRequirements{ requirements.size, requirements.alignment };
}

resource::BufferRef VulkanTransientResourceAllocator::createBuffer(
    const resource::BufferCreateDesc& createDesc, const gp::UInt32 heapIndex, const gp::UInt64 offset
) noexcept
{
    VkMemoryRequirements requirements{};
    if (!queryBufferRequirements(createDesc, requirements))
    {
        return resource::BufferRef{};
    }
    VulkanDeviceMemoryAllocation* const heap = acquirePlacement(createDesc.debugName, requirements, heapIndex, offset);
    if (heap == nullptr)
    {
        return resource::BufferRef{};
    }

    resource::BufferCreateDesc transientDesc = createDesc;
    transientDesc.usage |= resource::BufferUsageFlags::Transient;
    transientDesc.initialState = sync::ResourceAccess::Discard;

    const resource::BufferRef buffer(new VulkanBuffer(m_services, transientDesc, heap->getHandle(), offset));
    if (static_cast<const VulkanBuffer*>(buffer.get())->getHandle() == VK_NULL_HANDLE)
    {
        return resource::BufferRef{};
    }
    return buffer;
}

VulkanDeviceMemoryAllocation* VulkanTransientResourceAllocator::acquirePlacement(
    const gp::StringView debugName,
    const VkMemoryRequirements& requirements,
    const gp::UInt32 heapIndex,
    const gp::UInt64 offset
) noexcept
{
    const bool isAligned = (requirements.alignment == 0u) || ((offset % requirements.alignment) == 0u);
    if (!isAligned || (requirements.size > kDefaultHeapSize) || (offset > kDefaultHeapSize - requirements.size))
    {
        GP_LOG_ERROR(
            LogVulkanRHI,
            "Transient resource '{}' ({} bytes, alignment {}) does not fit at offset {} of a {}-byte heap.",
            debugName,
            requirements.size,
            requirements.alignment,
            offset,
            kDefaultHeapSize
        );
        return nullptr;
    }
    return acquireHeap(heapIndex, requirements.memoryTypeBits);
}

bool VulkanTransientResourceAllocator::queryBufferRequirements(
    const resource::BufferCreateDesc& createDesc, VkMemoryRequirements& outRequirements
) const noexcept
{
    const resource::BufferUsageFlags unplaceable =
        resource::BufferUsageFlags::AnyDynamic | resource::BufferUsageFlags::ReservedResource |
        resource::BufferUsageFlags::AccelerationStructure | resource::BufferUsageFlags::KeepCPUAccessible;
    if (createDesc.size == 0u || hasAnyBufferUsage(createDesc.usage, unplaceable))
    {
        return false;
    }

    const VkBufferUsageFlags usageFlags =
        translateBufferUsageFlags(m_services.device->getOptionalExtensions(), createDesc.usage, false);
    const VkBuffer probe = createVulkanBuffer(*m_services.device, gp::memory::align(createDesc.size, 4u), usageFlags);
    if (probe == VK_NULL_HANDLE)
    {
        return false;
    }
    const VkDevice deviceHandle = m_services.device->getHandle();
    vkGetBufferMemoryRequirements(deviceHandle, probe, &outRequirements);
    vkDestroyBuffer(deviceHandle, probe, GP_VULKAN_CPU_ALLOCATOR);

    // Whole granularity pages keep a live buffer and a live optimal image from ever sharing one.
    const VkDeviceSize granularity = m_services.device->getLimits().bufferImageGranularity;
    outRequirements.alignment = gp::memory::align(outRequirements.alignment, granularity);
    outRequirements.size = gp::memory::align(outRequirements.size, granularity);
    return true;
}

bool VulkanTransientResourceAllocator::queryImageRequirements(
    const resource::TextureCreateDesc& createDesc, VkMemoryRequirements& outRequirements
) const noexcept
{
    VulkanImageCreateInfo createInfo{};
    VkFormat viewFormat = VK_FORMAT_UNDEFINED;
    VkFormat storageFormat = VK_FORMAT_UNDEFINED;
    if (!generateVulkanImageCreateInfo(
            *m_services.device, createDesc, false, false, createInfo, viewFormat, storageFormat
        ))
    {
        return false;
    }

    const VkDevice deviceHandle = m_services.device->getHandle();
    VkImage probe = VK_NULL_HANDLE;
    if (vkCreateImage(deviceHandle, &createInfo.imageCreateInfo, GP_VULKAN_CPU_ALLOCATOR, &probe) != VK_SUCCESS)
    {
        return false;
    }
    vkGetImageMemoryRequirements(deviceHandle, probe, &outRequirements);
    vkDestroyImage(deviceHandle, probe, GP_VULKAN_CPU_ALLOCATOR);
    return true;
}

VulkanDeviceMemoryAllocation*
    VulkanTransientResourceAllocator::acquireHeap(const gp::UInt32 heapIndex, const gp::UInt32 memoryTypeBits) noexcept
{
    while (m_heaps.size() <= heapIndex)
    {
        m_heaps.pushBack(nullptr);
    }

    VulkanDeviceMemoryAllocation*& heap = m_heaps[heapIndex];
    if (heap == nullptr)
    {
        heap = m_services.memoryManager->getDeviceMemoryManager().alloc(
            true, kDefaultHeapSize, memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        if (heap == nullptr)
        {
            GP_LOG_ERROR(LogVulkanRHI, "Out of GPU memory allocating transient heap {}.", heapIndex);
            return nullptr;
        }
    }

    if ((memoryTypeBits & (1u << heap->getMemoryTypeIndex())) == 0u)
    {
        GP_LOG_ERROR(LogVulkanRHI, "Transient heap {} has a memory type the resource cannot use.", heapIndex);
        return nullptr;
    }
    return heap;
}

}   // namespace gp::rhi::vulkan
