// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/RayTracingAccelerationStructure.hpp"
#include "resources/VulkanResourceServices.hpp"
#include "RHIVulkan.hpp"
#include "views/DescriptorHandle.hpp"
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep

namespace gp::rhi::vulkan
{

/// @brief Translates RHI `RayTracingBuildFlags` to Vulkan `VkBuildAccelerationStructureFlagsKHR`.
/// @param[in] flags RHI build flags.
/// @return Vulkan build flags bitmask.
[[nodiscard]] VkBuildAccelerationStructureFlagsKHR
    translateVulkanBuildFlags(resource::RayTracingBuildFlags flags) noexcept;

/// @brief Translates RHI `RayTracingGeometryFlags` to Vulkan `VkGeometryFlagsKHR`.
/// @param[in] flags RHI geometry flags.
/// @return Vulkan geometry flags bitmask.
[[nodiscard]] VkGeometryFlagsKHR translateVulkanGeometryFlags(resource::RayTracingGeometryFlags flags) noexcept;

/// @brief Builds Vulkan triangle geometry arrays and primitive counts from `initializer`.
/// @param[in] initializer BLAS creation descriptor.
/// @param[out] outGeometries Receives one `VkAccelerationStructureGeometryKHR` per segment.
/// @param[out] outMaxPrimitives Receives one max primitive count per segment.
void buildVulkanGeometryDescriptions(
    const resource::RayTracingGeometryInitializer& initializer,
    gp::Vector<VkAccelerationStructureGeometryKHR>& outGeometries,
    gp::Vector<gp::UInt32>& outMaxPrimitives
) noexcept;

/// @brief Queries Vulkan build/update sizes for a BLAS (`vkGetAccelerationStructureBuildSizesKHR`).
/// @param[in] device Logical Vulkan device.
/// @param[in] initializer BLAS geometry segments and flags.
/// @return Required backing and scratch sizes in bytes.
[[nodiscard]] resource::RayTracingAccelerationStructureSizeInfo calcVulkanRayTracingGeometrySize(
    const VulkanDevice& device, const resource::RayTracingGeometryInitializer& initializer
) noexcept;

/// @brief Queries Vulkan build/update sizes for a TLAS (`vkGetAccelerationStructureBuildSizesKHR`).
/// @param[in] device Logical Vulkan device.
/// @param[in] initializer TLAS instance capacity and flags.
/// @return Required backing and scratch sizes in bytes.
[[nodiscard]] resource::RayTracingAccelerationStructureSizeInfo calcVulkanRayTracingSceneSize(
    const VulkanDevice& device, const resource::RayTracingSceneInitializer& initializer
) noexcept;

/// @brief Vulkan inputs of one cluster operation (`VK_NV_cluster_acceleration_structure`).
/// @details `info.opInput` points into `triangles` or `bottomLevel`, so the struct must not be copied once filled.
struct VulkanClusterOperationInput
{
    VkClusterAccelerationStructureInputInfoNV info{};                         ///< Operation, mode and bounds.
    VkClusterAccelerationStructureTriangleClusterInputNV triangles{};         ///< CLAS bounds.
    VkClusterAccelerationStructureClustersBottomLevelInputNV bottomLevel{};   ///< Clustered BLAS bounds.
};

/// @brief Fills the Vulkan inputs of a cluster operation.
/// @param[in] initializer RHI operation bounds.
/// @param[out] outInput Receives the Vulkan structs (`outInput.info` points into `outInput`).
void buildVulkanClusterOperationInput(
    const resource::RayTracingClusterOperationInitializer& initializer, VulkanClusterOperationInput& outInput
) noexcept;

/// @brief Queries Vulkan result and scratch sizes for a cluster operation
/// (`vkGetClusterAccelerationStructureBuildSizesNV`).
/// @param[in] device Logical Vulkan device.
/// @param[in] initializer Operation type, mode and bounds.
/// @return Required sizes in bytes (zeros without `VK_NV_cluster_acceleration_structure`).
[[nodiscard]] resource::RayTracingClusterOperationSize calcVulkanRayTracingClusterOperationSize(
    const VulkanDevice& device, const resource::RayTracingClusterOperationInitializer& initializer
) noexcept;

/// @brief Vulkan bottom-level acceleration structure (`VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR`).
class GP_RHI_VULKAN_API VulkanRayTracingGeometry final : public resource::RayTracingGeometry
{
public:
    /// @brief Creates the backing storage buffer, `VkAccelerationStructureKHR`, and optional compaction query pool.
    /// @param[in] services Device, memory, and deletion services.
    /// @param[in] initializer BLAS geometry segments and build flags.
    /// @param[in] backingBuffer Pre-allocated `BufferUsageFlags::AccelerationStructure` storage buffer.
    /// @param[in] sizeInfo Queried result/build/update byte sizes.
    VulkanRayTracingGeometry(
        const VulkanResourceServices& services,
        resource::RayTracingGeometryInitializer initializer,
        resource::BufferRef backingBuffer,
        const resource::RayTracingAccelerationStructureSizeInfo& sizeInfo
    ) noexcept;

    /// @copydoc resource::RayTracingGeometry::~RayTracingGeometry()
    virtual ~VulkanRayTracingGeometry() noexcept override;

    /// @brief Returns the native `VkAccelerationStructureKHR` handle.
    /// @return Vulkan AS handle.
    [[nodiscard]] VkAccelerationStructureKHR getHandle() const noexcept
    {
        return m_handle;
    }

    /// @brief Returns the optional single-slot compaction query pool (`VK_NULL_HANDLE` when `AllowCompaction` is
    /// unset).
    /// @return Vulkan query pool handle.
    [[nodiscard]] VkQueryPool getCompactionQueryPool() const noexcept
    {
        return m_compactionQueryPool;
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getDeviceAddress()
    [[nodiscard]] virtual gp::UInt64 getDeviceAddress() const noexcept override
    {
        return static_cast<gp::UInt64>(m_deviceAddress);
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getSizeInBytes()
    [[nodiscard]] virtual gp::UInt64 getSizeInBytes() const noexcept override
    {
        return m_sizeInfo.resultSize;
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getSizeInfo()
    [[nodiscard]] virtual resource::RayTracingAccelerationStructureSizeInfo getSizeInfo() const noexcept override
    {
        return m_sizeInfo;
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getBackingBuffer()
    [[nodiscard]] virtual resource::Buffer* getBackingBuffer() const noexcept override
    {
        return m_backingBuffer.get();
    }

    /// @copydoc resource::RayTracingAccelerationStructure::queryCompactedSize()
    [[nodiscard]] virtual gp::UInt64 queryCompactedSize() const noexcept override;

private:
    VulkanResourceServices m_services{};
    resource::BufferRef m_backingBuffer{};
    resource::RayTracingAccelerationStructureSizeInfo m_sizeInfo{};
    VkAccelerationStructureKHR m_handle{ VK_NULL_HANDLE };
    VkDeviceAddress m_deviceAddress{ 0u };
    VkQueryPool m_compactionQueryPool{ VK_NULL_HANDLE };
};

/// @brief Vulkan top-level acceleration structure (`VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR`).
/// @details Automatically allocates and updates a bindless `Binding::AccelerationStructure` slot in
///          `VulkanBindlessDescriptorManager` so shaders can trace via `gTLAS[handle.getIndex()]`.
class GP_RHI_VULKAN_API VulkanRayTracingScene final : public resource::RayTracingScene
{
public:
    /// @brief Creates the backing storage buffer, `VkAccelerationStructureKHR`, and bindless TLAS descriptor slot.
    /// @param[in] services Device, bindless, and deletion services.
    /// @param[in] initializer TLAS instance capacity and build flags.
    /// @param[in] backingBuffer Pre-allocated `BufferUsageFlags::AccelerationStructure` storage buffer.
    /// @param[in] sizeInfo Queried result/build/update byte sizes.
    VulkanRayTracingScene(
        const VulkanResourceServices& services,
        resource::RayTracingSceneInitializer initializer,
        resource::BufferRef backingBuffer,
        const resource::RayTracingAccelerationStructureSizeInfo& sizeInfo
    ) noexcept;

    /// @copydoc resource::RayTracingScene::~RayTracingScene()
    virtual ~VulkanRayTracingScene() noexcept override;

    /// @brief Returns the native `VkAccelerationStructureKHR` handle.
    /// @return Vulkan AS handle.
    [[nodiscard]] VkAccelerationStructureKHR getHandle() const noexcept
    {
        return m_handle;
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getDeviceAddress()
    [[nodiscard]] virtual gp::UInt64 getDeviceAddress() const noexcept override
    {
        return static_cast<gp::UInt64>(m_deviceAddress);
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getSizeInBytes()
    [[nodiscard]] virtual gp::UInt64 getSizeInBytes() const noexcept override
    {
        return m_sizeInfo.resultSize;
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getSizeInfo()
    [[nodiscard]] virtual resource::RayTracingAccelerationStructureSizeInfo getSizeInfo() const noexcept override
    {
        return m_sizeInfo;
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getBackingBuffer()
    [[nodiscard]] virtual resource::Buffer* getBackingBuffer() const noexcept override
    {
        return m_backingBuffer.get();
    }

    /// @copydoc resource::RayTracingAccelerationStructure::getBindlessHandle()
    [[nodiscard]] virtual view::DescriptorHandle getBindlessHandle() const noexcept override
    {
        return m_bindlessHandle;
    }

private:
    VulkanResourceServices m_services{};
    resource::BufferRef m_backingBuffer{};
    resource::RayTracingAccelerationStructureSizeInfo m_sizeInfo{};
    VkAccelerationStructureKHR m_handle{ VK_NULL_HANDLE };
    VkDeviceAddress m_deviceAddress{ 0u };
    view::DescriptorHandle m_bindlessHandle{};
};

}   // namespace gp::rhi::vulkan
