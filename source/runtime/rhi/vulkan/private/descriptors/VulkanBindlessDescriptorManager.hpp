// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "allocators/DescriptorAllocator.hpp"
#include "containers/arrays/Array.hpp"
#include "CoreMinimal.hpp"                             // IWYU pragma: keep
#include "descriptors/VulkanDescriptorSetsTypes.hpp"   // IWYU pragma: keep
#include "RHIVulkan.hpp"
#include "threading/sync/Mutex.hpp"
#include "views/DescriptorHandle.hpp"
#include "VulkanForward.hpp"      // IWYU pragma: keep
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep

namespace gp::rhi::vulkan
{

/// @brief Global bindless descriptor heap built on Vulkan 1.2+ `descriptor_indexing` (`UpdateAfterBind`).
/// @details One update-after-bind, partially bound descriptor set holds one unbounded array per descriptor kind:
///
///          | Binding | Vulkan descriptor                | RHI `DescriptorType`     | HLSL declaration (set
///          `kSetIndex`)                | | :------ | :------------------------------- | :----------------------- |
///          :------------------------------------------------ | | 0       | `SAMPLER`                        |
///          `Sampler`                | `SamplerState gSamplers[]`                        | | 1       | `SAMPLED_IMAGE`
///          | `TextureSRV`             | `Texture2D gTextures[]`                           | | 2       |
///          `STORAGE_IMAGE`                  | `TextureUAV`             | `RWTexture2D<float4> gRWTextures[]` | | 3 |
///          `UNIFORM_TEXEL_BUFFER`           | `TypedBufferSRV`         | `Buffer<float4> gBuffers[]` | | 4       |
///          `STORAGE_TEXEL_BUFFER`           | `TypedBufferUAV`         | `RWBuffer<float4> gRWBuffers[]` | | 5       |
///          `STORAGE_BUFFER`                 | `BufferSRV`, `BufferUAV` | `ByteAddressBuffer gRawBuffers[]` | | 6 |
///          `ACCELERATION_STRUCTURE_KHR`     | `AccelerationStructure`  | `RaytracingAccelerationStructure gTLAS[]` |
///
///          Binding 6 (`AccelerationStructure`) is populated only when the device enables
///          `VK_KHR_acceleration_structure` with `descriptorBindingAccelerationStructureUpdateAfterBind`.
///          Each resource owns a slot from the start to the end of its life; a shader reaches it by the slot index the
///          command context writes into its packed globals. The set sits after the per-stage sets
///          (`kSetIndex = Stage::NumGraphicsStages`), so every pipeline layout pads the gap with an empty layout,
///          and it is bound once per pipeline bind.
///
///          The design mirrors the slot model of a descriptor-buffer heap, so a later port to
///          `VK_EXT_descriptor_buffer` only replaces the storage, not the handles resources hold.
/// @note Thread-safe: allocation goes through the thread-safe `DescriptorAllocator`, descriptor writes are serialized.
class GP_RHI_VULKAN_API VulkanBindlessDescriptorManager final
{
public:
    /// @brief Descriptor set index of the bindless heap in every pipeline layout: the first set after the graphics
    ///        stages' own sets (compute uses set 0 only).
    /// @note Must equal `VulkanShaderFormat::kBindlessDescriptorSet`, which shaders hard-code as `[[vk::binding(b,
    /// 5)]]`.
    static constexpr gp::UInt32 kSetIndex = static_cast<gp::UInt32>(shader_stage::Stage::NumGraphicsStages);
    static_assert(kSetIndex == 5u, "Shaders declare the bindless heap at descriptor set 5.");

    /// @brief Bindings of the heap set, one per descriptor kind.
    enum class Binding : gp::UInt32
    {
        Sampler = 0u,
        SampledImage,
        StorageImage,
        UniformTexelBuffer,
        StorageTexelBuffer,
        StorageBuffer,
        AccelerationStructure,
        Count
    };

    /// @brief Constructs an uninitialized manager.
    /// @param[in] device Logical device.
    /// @param[in] deferredDeletionQueue Queue delaying slot reuse until the GPU is done; null frees immediately.
    VulkanBindlessDescriptorManager(VulkanDevice& device, VulkanDeferredDeletionQueue* deferredDeletionQueue) noexcept;

    /// @brief Destroys the heap set, its pool and its layouts.
    ~VulkanBindlessDescriptorManager() noexcept;

    VulkanBindlessDescriptorManager(const VulkanBindlessDescriptorManager&) = delete;
    VulkanBindlessDescriptorManager& operator=(const VulkanBindlessDescriptorManager&) = delete;
    VulkanBindlessDescriptorManager(VulkanBindlessDescriptorManager&&) = delete;
    VulkanBindlessDescriptorManager& operator=(VulkanBindlessDescriptorManager&&) = delete;

    /// @brief Creates the heap when the device supports it.
    /// @return True when the heap is live; false when the device lacks descriptor indexing or creation failed.
    bool initialize() noexcept;

    /// @brief Reports whether the heap is live.
    /// @return True after a successful `initialize()`.
    [[nodiscard]] bool isEnabled() const noexcept
    {
        return m_set != VK_NULL_HANDLE;
    }

    /// @brief Reports whether the bindless acceleration-structure (TLAS) table is active on this device.
    /// @return True when the heap is live and includes `Binding::AccelerationStructure`.
    [[nodiscard]] bool supportsAccelerationStructure() const noexcept
    {
        return isEnabled() && m_supportsAccelerationStructure;
    }

    /// @brief Returns the active slot capacity for `binding` on this initialized heap.
    /// @param[in] binding Heap binding.
    /// @return Active slot count, or `0` when the heap or binding is disabled.
    [[nodiscard]] gp::UInt32 getActiveCapacity(Binding binding) const noexcept;

    /// @brief Reserves a heap slot for a descriptor of `type`.
    /// @param[in] type Descriptor type; `CBV` and `Invalid` are not stored in the heap, and `AccelerationStructure`
    ///                 requires `supportsAccelerationStructure()`.
    /// @return Slot handle, or an invalid handle when the heap is disabled, the type is unsupported or the array is
    ///         full.
    [[nodiscard]] view::DescriptorHandle allocate(view::DescriptorType type) noexcept;

    /// @brief Returns a slot once in-flight GPU work can no longer read it.
    /// @param[in] handle Slot to release; invalid handles are ignored.
    void free(view::DescriptorHandle handle) noexcept;

    /// @brief Writes a sampler into its slot.
    /// @param[in] handle `Sampler` slot.
    /// @param[in] sampler Native sampler.
    void updateSampler(view::DescriptorHandle handle, VkSampler sampler) noexcept;

    /// @brief Writes an image view into a sampled or storage image slot.
    /// @param[in] handle `TextureSRV` or `TextureUAV` slot.
    /// @param[in] imageView Native image view.
    /// @param[in] layout Layout the image is in whenever a shader reads it through this slot.
    void updateImage(view::DescriptorHandle handle, VkImageView imageView, VkImageLayout layout) noexcept;

    /// @brief Writes a texel buffer view into its slot.
    /// @param[in] handle `TypedBufferSRV` or `TypedBufferUAV` slot.
    /// @param[in] bufferView Native buffer view.
    void updateTexelBuffer(view::DescriptorHandle handle, VkBufferView bufferView) noexcept;

    /// @brief Writes a storage buffer range into its slot.
    /// @param[in] handle `BufferSRV` or `BufferUAV` slot.
    /// @param[in] buffer Native buffer.
    /// @param[in] offset Byte offset of the range, allocation offset included.
    /// @param[in] range Byte size of the range.
    void updateBuffer(view::DescriptorHandle handle, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range) noexcept;

    /// @brief Writes a top-level acceleration structure (TLAS) into its bindless slot.
    /// @param[in] handle `AccelerationStructure` slot.
    /// @param[in] accelerationStructure Native `VkAccelerationStructureKHR` handle.
    void updateAccelerationStructure(
        view::DescriptorHandle handle, VkAccelerationStructureKHR accelerationStructure
    ) noexcept;

    /// @brief Binds the heap set into `pipelineLayout` at `kSetIndex`.
    /// @param[in] commandBuffer Command buffer in the recording state.
    /// @param[in] bindPoint Graphics or compute.
    /// @param[in] pipelineLayout Layout built with `getSetLayout()` at `kSetIndex`.
    void bind(
        VkCommandBuffer commandBuffer, VkPipelineBindPoint bindPoint, VkPipelineLayout pipelineLayout
    ) const noexcept;

    /// @brief Returns the layout of the heap set.
    /// @return Layout handle, or null while disabled.
    [[nodiscard]] VkDescriptorSetLayout getSetLayout() const noexcept
    {
        return m_setLayout;
    }

    /// @brief Returns a layout with no bindings, used to pad pipeline layouts up to `kSetIndex`.
    /// @return Layout handle, or null while disabled.
    [[nodiscard]] VkDescriptorSetLayout getEmptySetLayout() const noexcept
    {
        return m_emptySetLayout;
    }

    /// @brief Returns the capacity of one binding.
    /// @param[in] binding Heap binding.
    /// @return Number of slots.
    [[nodiscard]] static gp::UInt32 getCapacity(Binding binding) noexcept;

    /// @brief Maps an RHI descriptor type to the heap binding storing it.
    /// @param[in] type Descriptor type.
    /// @return Binding, or `Binding::Count` when the heap does not store the type.
    [[nodiscard]] static Binding getBinding(view::DescriptorType type) noexcept;

    /// @brief Returns the layout an image is in whenever a shader reaches it through a heap slot.
    /// @details Matches the default layout the barrier tracker parks a texture in for that access, since heap
    ///          descriptors are written once and not rewritten on layout transitions.
    /// @param[in] type `TextureSRV` or `TextureUAV`.
    /// @param[in] aspectFlags Aspects the image view covers.
    /// @param[in] device Logical device.
    /// @return Image layout to store in the descriptor.
    [[nodiscard]] static VkImageLayout
        getImageLayout(view::DescriptorType type, VkImageAspectFlags aspectFlags, const VulkanDevice& device) noexcept;

private:
    /// @brief Records one descriptor write under `m_writeMutex`.
    /// @param[in] handle Destination slot.
    /// @param[in] imageInfo Image or sampler payload; may be null.
    /// @param[in] bufferInfo Buffer payload; may be null.
    /// @param[in] texelBufferView Texel buffer payload; may be null.
    /// @param[in] pNext Optional extension write structure (such as `VkWriteDescriptorSetAccelerationStructureKHR`).
    void write(
        view::DescriptorHandle handle,
        const VkDescriptorImageInfo* imageInfo,
        const VkDescriptorBufferInfo* bufferInfo,
        const VkBufferView* texelBufferView,
        const void* pNext = nullptr
    ) noexcept;

    /// @brief Destroys every native object and returns to the disabled state.
    void destroy() noexcept;

    VulkanDevice& m_device;
    VulkanDeferredDeletionQueue* m_deferredDeletionQueue{ nullptr };
    VkDescriptorSetLayout m_setLayout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout m_emptySetLayout{ VK_NULL_HANDLE };
    VkDescriptorPool m_pool{ VK_NULL_HANDLE };
    VkDescriptorSet m_set{ VK_NULL_HANDLE };
    bool m_supportsAccelerationStructure{ false };
    gp::Array<gp::UInt32, static_cast<gp::USize>(Binding::Count)> m_activeCapacities{};
    gp::Array<allocator::DescriptorAllocator, static_cast<gp::USize>(Binding::Count)> m_allocators{};
    gp::thread::Mutex m_writeMutex{};
};

}   // namespace gp::rhi::vulkan
