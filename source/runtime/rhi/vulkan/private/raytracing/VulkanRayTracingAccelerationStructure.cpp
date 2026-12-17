// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "raytracing/VulkanRayTracingAccelerationStructure.hpp"
#include "descriptors/VulkanBindlessDescriptorManager.hpp"
#include "device/VulkanDevice.hpp"
#include "loader/VulkanCommandWrappers.hpp"
#include "logging/LogMacros.hpp"
#include "resources/VulkanBuffer.hpp"
#include "VulkanCommon.hpp"
#include "VulkanConfiguration.hpp"
#include <cstddef>

namespace gp::rhi::vulkan
{

namespace
{

[[nodiscard]] VkFormat translateVertexPositionFormat(const PixelFormat format) noexcept
{
    switch (format)
    {
    case PixelFormat::R32G32B32_Float:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case PixelFormat::R32G32B32A32_Float:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case PixelFormat::R32G32_Float:
        return VK_FORMAT_R32G32_SFLOAT;
    default:
        return VK_FORMAT_R32G32B32_SFLOAT;
    }
}

[[nodiscard]] VkIndexType translateIndexType(const gp::UInt32 indexStride) noexcept
{
    if (indexStride == 2u)
    {
        return VK_INDEX_TYPE_UINT16;
    }
    if (indexStride == 4u)
    {
        return VK_INDEX_TYPE_UINT32;
    }
    return VK_INDEX_TYPE_NONE_KHR;
}

}   // namespace

VkBuildAccelerationStructureFlagsKHR translateVulkanBuildFlags(const resource::RayTracingBuildFlags flags) noexcept
{
    using resource::RayTracingBuildFlags;
    VkBuildAccelerationStructureFlagsKHR out = 0u;
    if ((flags & RayTracingBuildFlags::AllowUpdate) != RayTracingBuildFlags::None)
    {
        out |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    }
    if ((flags & RayTracingBuildFlags::AllowCompaction) != RayTracingBuildFlags::None)
    {
        out |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    }
    if ((flags & RayTracingBuildFlags::FastTrace) != RayTracingBuildFlags::None)
    {
        out |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    }
    if ((flags & RayTracingBuildFlags::FastBuild) != RayTracingBuildFlags::None)
    {
        out |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    }
    if ((flags & RayTracingBuildFlags::LowMemory) != RayTracingBuildFlags::None)
    {
        out |= VK_BUILD_ACCELERATION_STRUCTURE_LOW_MEMORY_BIT_KHR;
    }
    return out;
}

VkGeometryFlagsKHR translateVulkanGeometryFlags(const resource::RayTracingGeometryFlags flags) noexcept
{
    using resource::RayTracingGeometryFlags;
    VkGeometryFlagsKHR out = 0u;
    if ((flags & RayTracingGeometryFlags::Opaque) != RayTracingGeometryFlags::None)
    {
        out |= VK_GEOMETRY_OPAQUE_BIT_KHR;
    }
    if ((flags & RayTracingGeometryFlags::NoDuplicateAnyHitInvocation) != RayTracingGeometryFlags::None)
    {
        out |= VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
    }
    return out;
}

void buildVulkanGeometryDescriptions(
    const resource::RayTracingGeometryInitializer& initializer,
    gp::Vector<VkAccelerationStructureGeometryKHR>& outGeometries,
    gp::Vector<gp::UInt32>& outMaxPrimitives
) noexcept
{
    outGeometries.clear();
    outMaxPrimitives.clear();
    outGeometries.reserve(initializer.segments.size());
    outMaxPrimitives.reserve(initializer.segments.size());

    for (const resource::RayTracingGeometrySegment& seg: initializer.segments)
    {
        VkAccelerationStructureGeometryKHR geom =
            zeroVulkanStruct<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.flags = translateVulkanGeometryFlags(seg.flags);

        VkAccelerationStructureGeometryTrianglesDataKHR& tris = geom.geometry.triangles;
        tris.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tris.vertexFormat = translateVertexPositionFormat(seg.vertexFormat);
        tris.vertexStride = static_cast<VkDeviceSize>(seg.vertexStride);
        tris.maxVertex = (seg.vertexCount > 0u) ? (seg.vertexCount - 1u) : 0u;
        if (seg.vertexBuffer != nullptr)
        {
            tris.vertexData.deviceAddress =
                static_cast<VkDeviceAddress>(seg.vertexBuffer->getDeviceAddress() + seg.vertexBufferOffset);
        }

        tris.indexType = (seg.indexBuffer != nullptr) ? translateIndexType(seg.indexStride) : VK_INDEX_TYPE_NONE_KHR;
        if (seg.indexBuffer != nullptr && tris.indexType != VK_INDEX_TYPE_NONE_KHR)
        {
            tris.indexData.deviceAddress =
                static_cast<VkDeviceAddress>(seg.indexBuffer->getDeviceAddress() + seg.indexBufferOffset);
        }

        outGeometries.pushBack(geom);
        outMaxPrimitives.pushBack(seg.primitiveCount);
    }
}

resource::RayTracingAccelerationStructureSizeInfo calcVulkanRayTracingGeometrySize(
    const VulkanDevice& device, const resource::RayTracingGeometryInitializer& initializer
) noexcept
{
    resource::RayTracingAccelerationStructureSizeInfo result{};
    if ((device.getOptionalExtensions().hasAccelerationStructure == 0u) || initializer.segments.isEmpty() ||
        (dynamic_api::vkGetAccelerationStructureBuildSizesKHR == nullptr))
    {
        return result;
    }

    gp::Vector<VkAccelerationStructureGeometryKHR> geometries;
    gp::Vector<gp::UInt32> maxPrimitives;
    buildVulkanGeometryDescriptions(initializer, geometries, maxPrimitives);

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo =
        zeroVulkanStruct<VkAccelerationStructureBuildGeometryInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR
        );
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = translateVulkanBuildFlags(initializer.buildFlags);
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = static_cast<gp::UInt32>(geometries.size());
    buildInfo.pGeometries = geometries.data();

    VkAccelerationStructureBuildSizesInfoKHR sizesInfo = zeroVulkanStruct<VkAccelerationStructureBuildSizesInfoKHR>(
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR
    );
    dynamic_api::vkGetAccelerationStructureBuildSizesKHR(
        device.getHandle(),
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &buildInfo,
        maxPrimitives.data(),
        &sizesInfo
    );

    result.resultSize = static_cast<gp::UInt64>(sizesInfo.accelerationStructureSize);
    result.buildScratchSize = static_cast<gp::UInt64>(sizesInfo.buildScratchSize);
    result.updateScratchSize = static_cast<gp::UInt64>(sizesInfo.updateScratchSize);
    return result;
}

// The RHI records are written by shaders, so they must match the Vulkan input layouts byte for byte.
static_assert(
    sizeof(resource::RayTracingClusterTriangleDesc) == sizeof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV)
);
static_assert(
    offsetof(resource::RayTracingClusterTriangleDesc, indexBuffer) ==
    offsetof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV, indexBuffer)
);
static_assert(
    offsetof(resource::RayTracingClusterTriangleDesc, vertexBuffer) ==
    offsetof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV, vertexBuffer)
);
static_assert(
    sizeof(resource::RayTracingClusterBlasDesc) == sizeof(VkClusterAccelerationStructureBuildClustersBottomLevelInfoNV)
);
static_assert(
    offsetof(resource::RayTracingClusterBlasDesc, clusterReferences) ==
    offsetof(VkClusterAccelerationStructureBuildClustersBottomLevelInfoNV, clusterReferences)
);

void buildVulkanClusterOperationInput(
    const resource::RayTracingClusterOperationInitializer& initializer, VulkanClusterOperationInput& outInput
) noexcept
{
    outInput.info = zeroVulkanStruct<VkClusterAccelerationStructureInputInfoNV>(
        VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_INPUT_INFO_NV
    );
    outInput.info.maxAccelerationStructureCount = initializer.maxResultCount;
    // Only the trace/build trade-off applies to cluster operations.
    outInput.info.flags = translateVulkanBuildFlags(
        initializer.buildFlags & (resource::RayTracingBuildFlags::FastTrace | resource::RayTracingBuildFlags::FastBuild)
    );
    outInput.info.opMode = (initializer.mode == resource::RayTracingClusterOperationMode::ExplicitDestinations)
                               ? VK_CLUSTER_ACCELERATION_STRUCTURE_OP_MODE_EXPLICIT_DESTINATIONS_NV
                               : VK_CLUSTER_ACCELERATION_STRUCTURE_OP_MODE_IMPLICIT_DESTINATIONS_NV;
    if (initializer.type == resource::RayTracingClusterOperationType::BuildClustersBottomLevel)
    {
        outInput.bottomLevel = zeroVulkanStruct<VkClusterAccelerationStructureClustersBottomLevelInputNV>(
            VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_CLUSTERS_BOTTOM_LEVEL_INPUT_NV
        );
        outInput.bottomLevel.maxClusterCountPerAccelerationStructure = initializer.maxClustersPerBlas;
        outInput.bottomLevel.maxTotalClusterCount = initializer.maxTotalClusterCount;
        outInput.info.opType = VK_CLUSTER_ACCELERATION_STRUCTURE_OP_TYPE_BUILD_CLUSTERS_BOTTOM_LEVEL_NV;
        outInput.info.opInput.pClustersBottomLevel = &outInput.bottomLevel;
        return;
    }
    outInput.triangles = zeroVulkanStruct<VkClusterAccelerationStructureTriangleClusterInputNV>(
        VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_TRIANGLE_CLUSTER_INPUT_NV
    );
    outInput.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    outInput.triangles.maxGeometryIndexValue = initializer.maxGeometryIndex;
    outInput.triangles.maxClusterUniqueGeometryCount = 1u;
    outInput.triangles.maxClusterTriangleCount = initializer.maxTrianglesPerCluster;
    outInput.triangles.maxClusterVertexCount = initializer.maxVerticesPerCluster;
    outInput.triangles.maxTotalTriangleCount = initializer.maxTotalTriangleCount;
    outInput.triangles.maxTotalVertexCount = initializer.maxTotalVertexCount;
    outInput.info.opType = VK_CLUSTER_ACCELERATION_STRUCTURE_OP_TYPE_BUILD_TRIANGLE_CLUSTER_NV;
    outInput.info.opInput.pTriangleClusters = &outInput.triangles;
}

resource::RayTracingClusterOperationSize calcVulkanRayTracingClusterOperationSize(
    const VulkanDevice& device, const resource::RayTracingClusterOperationInitializer& initializer
) noexcept
{
    resource::RayTracingClusterOperationSize result{};
    if ((device.getOptionalExtensions().hasNVClusterAccelerationStructure == 0u) ||
        (dynamic_api::vkGetClusterAccelerationStructureBuildSizesNV == nullptr) || (initializer.maxResultCount == 0u))
    {
        return result;
    }
    VulkanClusterOperationInput input{};
    buildVulkanClusterOperationInput(initializer, input);
    VkAccelerationStructureBuildSizesInfoKHR sizesInfo = zeroVulkanStruct<VkAccelerationStructureBuildSizesInfoKHR>(
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR
    );
    dynamic_api::vkGetClusterAccelerationStructureBuildSizesNV(device.getHandle(), &input.info, &sizesInfo);
    result.resultMaxSizeInBytes = static_cast<gp::UInt64>(sizesInfo.accelerationStructureSize);
    result.scratchSizeInBytes = static_cast<gp::UInt64>(sizesInfo.buildScratchSize);
    return result;
}

resource::RayTracingAccelerationStructureSizeInfo calcVulkanRayTracingSceneSize(
    const VulkanDevice& device, const resource::RayTracingSceneInitializer& initializer
) noexcept
{
    resource::RayTracingAccelerationStructureSizeInfo result{};
    if ((device.getOptionalExtensions().hasAccelerationStructure == 0u) ||
        (dynamic_api::vkGetAccelerationStructureBuildSizesKHR == nullptr))
    {
        return result;
    }

    VkAccelerationStructureGeometryKHR instancesGeom =
        zeroVulkanStruct<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
    instancesGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    instancesGeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    instancesGeom.geometry.instances.arrayOfPointers = VK_FALSE;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo =
        zeroVulkanStruct<VkAccelerationStructureBuildGeometryInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR
        );
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags = translateVulkanBuildFlags(initializer.buildFlags);
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = 1u;
    buildInfo.pGeometries = &instancesGeom;

    const gp::UInt32 maxCount = (initializer.maxInstances > 0u) ? initializer.maxInstances : 1u;
    VkAccelerationStructureBuildSizesInfoKHR sizesInfo = zeroVulkanStruct<VkAccelerationStructureBuildSizesInfoKHR>(
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR
    );
    dynamic_api::vkGetAccelerationStructureBuildSizesKHR(
        device.getHandle(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &maxCount, &sizesInfo
    );

    result.resultSize = static_cast<gp::UInt64>(sizesInfo.accelerationStructureSize);
    result.buildScratchSize = static_cast<gp::UInt64>(sizesInfo.buildScratchSize);
    result.updateScratchSize = static_cast<gp::UInt64>(sizesInfo.updateScratchSize);
    return result;
}

VulkanRayTracingGeometry::VulkanRayTracingGeometry(
    const VulkanResourceServices& services,
    resource::RayTracingGeometryInitializer initializer,
    resource::BufferRef backingBuffer,
    const resource::RayTracingAccelerationStructureSizeInfo& sizeInfo
) noexcept
    : resource::RayTracingGeometry(std::move(initializer))
    , m_services(services)
    , m_backingBuffer(std::move(backingBuffer))
    , m_sizeInfo(sizeInfo)
{
    if ((m_services.device == nullptr) || !m_backingBuffer.isValid() || (m_sizeInfo.resultSize == 0u) ||
        (dynamic_api::vkCreateAccelerationStructureKHR == nullptr))
    {
        return;
    }

    auto* const vkBuf = static_cast<VulkanBuffer*>(m_backingBuffer.get());
    VkAccelerationStructureCreateInfoKHR createInfo = zeroVulkanStruct<VkAccelerationStructureCreateInfoKHR>(
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR
    );
    createInfo.buffer = vkBuf->getHandle();
    createInfo.offset = static_cast<VkDeviceSize>(vkBuf->getOffset());
    createInfo.size = static_cast<VkDeviceSize>(m_sizeInfo.resultSize);
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

    const VkResult res = dynamic_api::vkCreateAccelerationStructureKHR(
        m_services.device->getHandle(), &createInfo, GP_VULKAN_CPU_ALLOCATOR, &m_handle
    );
    if (res != VK_SUCCESS)
    {
        GP_LOG_ERROR(LogVulkanRHI, "vkCreateAccelerationStructureKHR (BLAS) failed ({}).", static_cast<gp::Int32>(res));
        m_handle = VK_NULL_HANDLE;
        return;
    }

    if (dynamic_api::vkGetAccelerationStructureDeviceAddressKHR != nullptr)
    {
        VkAccelerationStructureDeviceAddressInfoKHR addrInfo =
            zeroVulkanStruct<VkAccelerationStructureDeviceAddressInfoKHR>(
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR
            );
        addrInfo.accelerationStructure = m_handle;
        m_deviceAddress =
            dynamic_api::vkGetAccelerationStructureDeviceAddressKHR(m_services.device->getHandle(), &addrInfo);
    }

    if ((m_initializer.buildFlags & resource::RayTracingBuildFlags::AllowCompaction) !=
        resource::RayTracingBuildFlags::None)
    {
        VkQueryPoolCreateInfo qpInfo =
            zeroVulkanStruct<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
        qpInfo.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
        qpInfo.queryCount = 1u;
        if (vkCreateQueryPool(
                m_services.device->getHandle(), &qpInfo, GP_VULKAN_CPU_ALLOCATOR, &m_compactionQueryPool
            ) != VK_SUCCESS)
        {
            m_compactionQueryPool = VK_NULL_HANDLE;
        }
    }
}

VulkanRayTracingGeometry::~VulkanRayTracingGeometry() noexcept
{
    if (m_services.device != nullptr)
    {
        if (m_compactionQueryPool != VK_NULL_HANDLE)
        {
            vkDestroyQueryPool(m_services.device->getHandle(), m_compactionQueryPool, GP_VULKAN_CPU_ALLOCATOR);
            m_compactionQueryPool = VK_NULL_HANDLE;
        }
        if (m_handle != VK_NULL_HANDLE)
        {
            m_services.enqueueAccelerationStructureDeletion(m_handle);
            m_handle = VK_NULL_HANDLE;
        }
    }
}

gp::UInt64 VulkanRayTracingGeometry::queryCompactedSize() const noexcept
{
    if ((m_services.device == nullptr) || (m_compactionQueryPool == VK_NULL_HANDLE))
    {
        return 0u;
    }
    gp::UInt64 compactedBytes = 0u;
    const VkResult res = vkGetQueryPoolResults(
        m_services.device->getHandle(),
        m_compactionQueryPool,
        0u,
        1u,
        sizeof(gp::UInt64),
        &compactedBytes,
        sizeof(gp::UInt64),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT
    );
    return (res == VK_SUCCESS) ? compactedBytes : 0u;
}

VulkanRayTracingScene::VulkanRayTracingScene(
    const VulkanResourceServices& services,
    resource::RayTracingSceneInitializer initializer,
    resource::BufferRef backingBuffer,
    const resource::RayTracingAccelerationStructureSizeInfo& sizeInfo
) noexcept
    : resource::RayTracingScene(std::move(initializer))
    , m_services(services)
    , m_backingBuffer(std::move(backingBuffer))
    , m_sizeInfo(sizeInfo)
{
    if ((m_services.device == nullptr) || !m_backingBuffer.isValid() || (m_sizeInfo.resultSize == 0u) ||
        (dynamic_api::vkCreateAccelerationStructureKHR == nullptr))
    {
        return;
    }

    auto* const vkBuf = static_cast<VulkanBuffer*>(m_backingBuffer.get());
    VkAccelerationStructureCreateInfoKHR createInfo = zeroVulkanStruct<VkAccelerationStructureCreateInfoKHR>(
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR
    );
    createInfo.buffer = vkBuf->getHandle();
    createInfo.offset = static_cast<VkDeviceSize>(vkBuf->getOffset());
    createInfo.size = static_cast<VkDeviceSize>(m_sizeInfo.resultSize);
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

    const VkResult res = dynamic_api::vkCreateAccelerationStructureKHR(
        m_services.device->getHandle(), &createInfo, GP_VULKAN_CPU_ALLOCATOR, &m_handle
    );
    if (res != VK_SUCCESS)
    {
        GP_LOG_ERROR(LogVulkanRHI, "vkCreateAccelerationStructureKHR (TLAS) failed ({}).", static_cast<gp::Int32>(res));
        m_handle = VK_NULL_HANDLE;
        return;
    }

    if (dynamic_api::vkGetAccelerationStructureDeviceAddressKHR != nullptr)
    {
        VkAccelerationStructureDeviceAddressInfoKHR addrInfo =
            zeroVulkanStruct<VkAccelerationStructureDeviceAddressInfoKHR>(
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR
            );
        addrInfo.accelerationStructure = m_handle;
        m_deviceAddress =
            dynamic_api::vkGetAccelerationStructureDeviceAddressKHR(m_services.device->getHandle(), &addrInfo);
    }

    if ((m_services.bindlessManager != nullptr) && m_services.bindlessManager->supportsAccelerationStructure())
    {
        m_bindlessHandle = m_services.bindlessManager->allocate(view::DescriptorType::AccelerationStructure);
        if (m_bindlessHandle.isValid())
        {
            m_services.bindlessManager->updateAccelerationStructure(m_bindlessHandle, m_handle);
        }
    }
}

VulkanRayTracingScene::~VulkanRayTracingScene() noexcept
{
    if ((m_services.bindlessManager != nullptr) && m_bindlessHandle.isValid())
    {
        m_services.bindlessManager->free(m_bindlessHandle);
        m_bindlessHandle = {};
    }
    if ((m_services.device != nullptr) && (m_handle != VK_NULL_HANDLE))
    {
        m_services.enqueueAccelerationStructureDeletion(m_handle);
        m_handle = VK_NULL_HANDLE;
    }
}

}   // namespace gp::rhi::vulkan
