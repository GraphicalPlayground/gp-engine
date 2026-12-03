// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "allocators/TransientResourceAllocator.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "resources/VulkanResourceServices.hpp"
#include "RHIVulkan.hpp"
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep

namespace gp::rhi::vulkan
{

class VulkanDeviceMemoryAllocation;

/// @brief Vulkan transient heap allocator: `VkDeviceMemory` pages with images bound at caller-chosen offsets.
/// @details Each heap is one device-local `VkDeviceMemory` of `kDefaultHeapSize` bytes, allocated the first time a
///          texture is placed in it. `createTexture()` creates a `VkImage`, checks the placement against the image's
///          memory requirements and binds it with `vkBindImageMemory`. Which images share bytes is the caller's
///          decision; the barriers that make each switch safe come from `TransitionCreateInfo::aliasingInfos`.
/// @note A heap's memory type is picked from the first image placed in it; a later image whose `memoryTypeBits`
///       exclude that type is rejected (device-local optimal-tiling images share one type on desktop GPUs).
class GP_RHI_VULKAN_API VulkanTransientResourceAllocator final : public allocator::IRHITransientResourceAllocator
{
public:
    /// @brief Byte size of every heap.
    static constexpr gp::UInt64 kDefaultHeapSize = 128ull * 1024ull * 1024ull;

    /// @brief Creates an allocator with no heap yet.
    /// @param[in] services Device, memory and deletion services; copied.
    explicit VulkanTransientResourceAllocator(const VulkanResourceServices& services) noexcept;

    /// @brief Releases every heap through the deferred deletion queue.
    virtual ~VulkanTransientResourceAllocator() noexcept override;

    VulkanTransientResourceAllocator(const VulkanTransientResourceAllocator&) = delete;
    VulkanTransientResourceAllocator& operator=(const VulkanTransientResourceAllocator&) = delete;

    /// @copydoc IRHITransientResourceAllocator::getHeapSize()
    [[nodiscard]] virtual gp::UInt64 getHeapSize() const noexcept override;

    /// @copydoc IRHITransientResourceAllocator::getHeapCount()
    [[nodiscard]] virtual gp::UInt32 getHeapCount() const noexcept override;

    /// @copydoc IRHITransientResourceAllocator::getTextureRequirements()
    /// @note Creates and destroys a throwaway `VkImage` to query `vkGetImageMemoryRequirements`.
    [[nodiscard]] virtual allocator::TransientAllocationRequirements
        getTextureRequirements(const resource::TextureCreateDesc& createDesc) noexcept override;

    /// @copydoc IRHITransientResourceAllocator::createTexture()
    [[nodiscard]] virtual resource::TextureRef createTexture(
        const resource::TextureCreateDesc& createDesc, gp::UInt32 heapIndex, gp::UInt64 offset
    ) noexcept override;

    /// @copydoc IRHITransientResourceAllocator::getBufferRequirements()
    /// @note Size and alignment are rounded up to `bufferImageGranularity`, so a buffer never shares a granularity
    ///       page with an optimal-tiling image that is alive at the same time.
    [[nodiscard]] virtual allocator::TransientAllocationRequirements
        getBufferRequirements(const resource::BufferCreateDesc& createDesc) noexcept override;

    /// @copydoc IRHITransientResourceAllocator::createBuffer()
    /// @note Binds its own `VkBuffer` with `vkBindBufferMemory()`; the heap memory stays with the allocator.
    [[nodiscard]] virtual resource::BufferRef createBuffer(
        const resource::BufferCreateDesc& createDesc, gp::UInt32 heapIndex, gp::UInt64 offset
    ) noexcept override;

private:
    /// @brief Queries the memory requirements of the image `createDesc` describes.
    /// @param[in] createDesc Texture description.
    /// @param[out] outRequirements Receives size, alignment and memory type bits.
    /// @return False if the description does not fit the device or image creation failed.
    [[nodiscard]] bool queryImageRequirements(
        const resource::TextureCreateDesc& createDesc, VkMemoryRequirements& outRequirements
    ) const noexcept;

    /// @brief Returns heap `heapIndex`, allocating it (and growing the heap list up to it) if needed.
    /// @param[in] heapIndex Heap to fetch.
    /// @param[in] memoryTypeBits Memory types acceptable to the resource being placed.
    /// @return The heap memory, or `nullptr` if allocation failed or its memory type does not fit.
    /// @brief Validates `[offset, offset + requirements.size)` against the heap and returns the heap to bind into.
    /// @param[in] debugName Resource name for the error log.
    /// @param[in] requirements Native requirements of the resource.
    /// @param[in] heapIndex Heap index.
    /// @param[in] offset Byte offset inside the heap.
    /// @return Heap allocation, or null if the placement is invalid or memory ran out.
    [[nodiscard]] VulkanDeviceMemoryAllocation* acquirePlacement(
        gp::StringView debugName, const VkMemoryRequirements& requirements, gp::UInt32 heapIndex, gp::UInt64 offset
    ) noexcept;

    /// @brief Queries the native memory requirements of a placeable buffer through a throwaway `VkBuffer`.
    /// @param[in] createDesc Buffer description.
    /// @param[out] outRequirements Receives the requirements, granularity-rounded.
    /// @return False if the buffer cannot be placed (CPU-written, reserved, acceleration structure or empty).
    [[nodiscard]] bool queryBufferRequirements(
        const resource::BufferCreateDesc& createDesc, VkMemoryRequirements& outRequirements
    ) const noexcept;

    [[nodiscard]] VulkanDeviceMemoryAllocation* acquireHeap(gp::UInt32 heapIndex, gp::UInt32 memoryTypeBits) noexcept;

    VulkanResourceServices m_services{};
    gp::Vector<VulkanDeviceMemoryAllocation*> m_heaps{};
};

}   // namespace gp::rhi::vulkan
