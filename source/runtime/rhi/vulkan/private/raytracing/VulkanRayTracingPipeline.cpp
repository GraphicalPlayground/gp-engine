// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "raytracing/VulkanRayTracingPipeline.hpp"
#include "containers/arrays/Array.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "descriptors/VulkanBindlessDescriptorManager.hpp"
#include "device/VulkanDevice.hpp"
#include "loader/VulkanCommandWrappers.hpp"
#include "logging/LogMacros.hpp"
#include "VulkanCommon.hpp"
#include "VulkanConfiguration.hpp"
#include <cstring>   // IWYU pragma: keep

namespace gp::rhi::vulkan
{

VkShaderModule
    createVulkanRayTracingShaderModule(const VulkanDevice& device, const gp::ConstVectorView<gp::UInt8> code) noexcept
{
    if (code.isEmpty() || ((code.size() % 4u) != 0u))
    {
        return VK_NULL_HANDLE;
    }

    VkShaderModuleCreateInfo createInfo =
        zeroVulkanStruct<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const gp::UInt32*>(code.data());

    VkShaderModule module = VK_NULL_HANDLE;
    const VkResult res = vkCreateShaderModule(device.getHandle(), &createInfo, GP_VULKAN_CPU_ALLOCATOR, &module);
    if (res != VK_SUCCESS)
    {
        GP_LOG_ERROR(LogVulkanRHI, "vkCreateShaderModule (RT) failed ({}).", static_cast<gp::Int32>(res));
        return VK_NULL_HANDLE;
    }
    return module;
}

VulkanRayGenShader::VulkanRayGenShader(const VulkanDevice& device, const gp::ConstVectorView<gp::UInt8> code) noexcept
    : m_device(device)
    , m_module(createVulkanRayTracingShaderModule(device, code))
{}

VulkanRayGenShader::~VulkanRayGenShader() noexcept
{
    if (m_module != VK_NULL_HANDLE)
    {
        vkDestroyShaderModule(m_device.getHandle(), m_module, GP_VULKAN_CPU_ALLOCATOR);
        m_module = VK_NULL_HANDLE;
    }
}

VulkanRayMissShader::VulkanRayMissShader(const VulkanDevice& device, const gp::ConstVectorView<gp::UInt8> code) noexcept
    : m_device(device)
    , m_module(createVulkanRayTracingShaderModule(device, code))
{}

VulkanRayMissShader::~VulkanRayMissShader() noexcept
{
    if (m_module != VK_NULL_HANDLE)
    {
        vkDestroyShaderModule(m_device.getHandle(), m_module, GP_VULKAN_CPU_ALLOCATOR);
        m_module = VK_NULL_HANDLE;
    }
}

VulkanRayHitGroupShader::VulkanRayHitGroupShader(
    const VulkanDevice& device, const gp::ConstVectorView<gp::UInt8> code
) noexcept
    : m_device(device)
    , m_module(createVulkanRayTracingShaderModule(device, code))
{}

VulkanRayHitGroupShader::~VulkanRayHitGroupShader() noexcept
{
    if (m_module != VK_NULL_HANDLE)
    {
        vkDestroyShaderModule(m_device.getHandle(), m_module, GP_VULKAN_CPU_ALLOCATOR);
        m_module = VK_NULL_HANDLE;
    }
}

VulkanRayCallableShader::VulkanRayCallableShader(
    const VulkanDevice& device, const gp::ConstVectorView<gp::UInt8> code
) noexcept
    : m_device(device)
    , m_module(createVulkanRayTracingShaderModule(device, code))
{}

VulkanRayCallableShader::~VulkanRayCallableShader() noexcept
{
    if (m_module != VK_NULL_HANDLE)
    {
        vkDestroyShaderModule(m_device.getHandle(), m_module, GP_VULKAN_CPU_ALLOCATOR);
        m_module = VK_NULL_HANDLE;
    }
}

VulkanRayTracingPipelineState::VulkanRayTracingPipelineState(
    const VulkanResourceServices& services, const pipeline::RayTracingPipelineStateDesc& desc
) noexcept
    : m_services(services)
{
    if ((m_services.device == nullptr) || (desc.rayGenShader == nullptr) ||
        (m_services.device->getOptionalExtensions().hasRayTracingPipeline == 0u) ||
        (dynamic_api::vkCreateRayTracingPipelinesKHR == nullptr))
    {
        return;
    }

    const auto& rtProps = m_services.device->getOptionalExtensionProperties().rayTracingPipelineProps;
    m_handleSize = rtProps.shaderGroupHandleSize;
    m_handleAlignment = (rtProps.shaderGroupHandleAlignment > 0u) ? rtProps.shaderGroupHandleAlignment : m_handleSize;
    m_baseAlignment = (rtProps.shaderGroupBaseAlignment > 0u) ? rtProps.shaderGroupBaseAlignment : m_handleAlignment;

    // Build pipeline layout with bindless heap at Set 5 (`VulkanBindlessDescriptorManager::kSetIndex`).
    gp::Array<VkDescriptorSetLayout, VulkanBindlessDescriptorManager::kSetIndex + 1u> setLayouts{};
    gp::UInt32 setLayoutCount = 0u;
    if ((m_services.bindlessManager != nullptr) && m_services.bindlessManager->isEnabled())
    {
        for (gp::UInt32 i = 0u; i < VulkanBindlessDescriptorManager::kSetIndex; ++i)
        {
            setLayouts[i] = m_services.bindlessManager->getEmptySetLayout();
        }
        setLayouts[VulkanBindlessDescriptorManager::kSetIndex] = m_services.bindlessManager->getSetLayout();
        setLayoutCount = static_cast<gp::UInt32>(setLayouts.size());
    }

    VkPipelineLayoutCreateInfo layoutInfo =
        zeroVulkanStruct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    layoutInfo.setLayoutCount = setLayoutCount;
    layoutInfo.pSetLayouts = (setLayoutCount > 0u) ? setLayouts.data() : nullptr;

    if (vkCreatePipelineLayout(
            m_services.device->getHandle(), &layoutInfo, GP_VULKAN_CPU_ALLOCATOR, &m_pipelineLayout
        ) != VK_SUCCESS)
    {
        m_pipelineLayout = VK_NULL_HANDLE;
        return;
    }

    gp::Vector<VkPipelineShaderStageCreateInfo> stages;
    gp::Vector<VkRayTracingShaderGroupCreateInfoKHR> groups;

    const auto addStage =
        [&stages](const VkShaderStageFlagBits stageBit, const VkShaderModule mod) noexcept -> gp::UInt32
    {
        VkPipelineShaderStageCreateInfo stage =
            zeroVulkanStruct<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        stage.stage = stageBit;
        stage.module = mod;
        stage.pName = "main";
        const gp::UInt32 idx = static_cast<gp::UInt32>(stages.size());
        stages.pushBack(stage);
        return idx;
    };

    const auto makeGeneralGroup = [](const gp::UInt32 stageIdx) noexcept -> VkRayTracingShaderGroupCreateInfoKHR
    {
        VkRayTracingShaderGroupCreateInfoKHR grp = zeroVulkanStruct<VkRayTracingShaderGroupCreateInfoKHR>(
            VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR
        );
        grp.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        grp.generalShader = stageIdx;
        grp.closestHitShader = VK_SHADER_UNUSED_KHR;
        grp.anyHitShader = VK_SHADER_UNUSED_KHR;
        grp.intersectionShader = VK_SHADER_UNUSED_KHR;
        return grp;
    };

    // Group 0: RayGen.
    const VkShaderModule rgenMod = static_cast<const VulkanRayGenShader*>(desc.rayGenShader)->getModule();
    if (rgenMod == VK_NULL_HANDLE)
    {
        return;
    }
    groups.pushBack(makeGeneralGroup(addStage(VK_SHADER_STAGE_RAYGEN_BIT_KHR, rgenMod)));

    // Miss groups.
    for (shader::RayMissShader* const miss: desc.missShaders)
    {
        if (miss == nullptr)
        {
            continue;
        }
        const VkShaderModule mod = static_cast<const VulkanRayMissShader*>(miss)->getModule();
        if (mod != VK_NULL_HANDLE)
        {
            groups.pushBack(makeGeneralGroup(addStage(VK_SHADER_STAGE_MISS_BIT_KHR, mod)));
            ++m_missGroupCount;
        }
    }

    // Hit groups.
    for (shader::RayHitGroupShader* const hit: desc.hitGroupShaders)
    {
        if (hit == nullptr)
        {
            continue;
        }
        const VkShaderModule mod = static_cast<const VulkanRayHitGroupShader*>(hit)->getModule();
        if (mod != VK_NULL_HANDLE)
        {
            VkRayTracingShaderGroupCreateInfoKHR grp = zeroVulkanStruct<VkRayTracingShaderGroupCreateInfoKHR>(
                VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR
            );
            grp.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
            grp.generalShader = VK_SHADER_UNUSED_KHR;
            grp.closestHitShader = addStage(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, mod);
            grp.anyHitShader = VK_SHADER_UNUSED_KHR;
            grp.intersectionShader = VK_SHADER_UNUSED_KHR;
            groups.pushBack(grp);
            ++m_hitGroupCount;
        }
    }

    // Callable groups.
    for (shader::RayCallableShader* const callable: desc.callableShaders)
    {
        if (callable == nullptr)
        {
            continue;
        }
        const VkShaderModule mod = static_cast<const VulkanRayCallableShader*>(callable)->getModule();
        if (mod != VK_NULL_HANDLE)
        {
            groups.pushBack(makeGeneralGroup(addStage(VK_SHADER_STAGE_CALLABLE_BIT_KHR, mod)));
            ++m_callableGroupCount;
        }
    }

    m_totalGroupCount = static_cast<gp::UInt32>(groups.size());

    VkRayTracingPipelineCreateInfoKHR pipeInfo =
        zeroVulkanStruct<VkRayTracingPipelineCreateInfoKHR>(VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR);
    pipeInfo.stageCount = static_cast<gp::UInt32>(stages.size());
    pipeInfo.pStages = stages.data();
    pipeInfo.groupCount = static_cast<gp::UInt32>(groups.size());
    pipeInfo.pGroups = groups.data();
    pipeInfo.maxPipelineRayRecursionDepth = (desc.maxRayRecursionDepth > 0u) ? desc.maxRayRecursionDepth : 1u;
    pipeInfo.layout = m_pipelineLayout;
    // A pipeline only sees clustered BLAS in its TLAS when it opts in.
    VkRayTracingPipelineClusterAccelerationStructureCreateInfoNV clusterInfo =
        zeroVulkanStruct<VkRayTracingPipelineClusterAccelerationStructureCreateInfoNV>(
            VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CLUSTER_ACCELERATION_STRUCTURE_CREATE_INFO_NV
        );
    if (m_services.device->getOptionalExtensions().hasNVClusterAccelerationStructure != 0u)
    {
        clusterInfo.allowClusterAccelerationStructure = VK_TRUE;
        pipeInfo.pNext = &clusterInfo;
    }

    const VkResult res = dynamic_api::vkCreateRayTracingPipelinesKHR(
        m_services.device->getHandle(),
        VK_NULL_HANDLE,
        VK_NULL_HANDLE,
        1u,
        &pipeInfo,
        GP_VULKAN_CPU_ALLOCATOR,
        &m_pipeline
    );
    if (res != VK_SUCCESS)
    {
        GP_LOG_ERROR(LogVulkanRHI, "vkCreateRayTracingPipelinesKHR failed ({}).", static_cast<gp::Int32>(res));
        m_pipeline = VK_NULL_HANDLE;
    }
}

VulkanRayTracingPipelineState::~VulkanRayTracingPipelineState() noexcept
{
    if (m_services.device != nullptr)
    {
        if (m_pipeline != VK_NULL_HANDLE)
        {
            vkDestroyPipeline(m_services.device->getHandle(), m_pipeline, GP_VULKAN_CPU_ALLOCATOR);
            m_pipeline = VK_NULL_HANDLE;
        }
        if (m_pipelineLayout != VK_NULL_HANDLE)
        {
            vkDestroyPipelineLayout(m_services.device->getHandle(), m_pipelineLayout, GP_VULKAN_CPU_ALLOCATOR);
            m_pipelineLayout = VK_NULL_HANDLE;
        }
    }
}

VulkanShaderBindingTable::VulkanShaderBindingTable(
    resource::BufferRef sbtBuffer,
    const pipeline::ShaderBindingTableRegion& rayGenRegion,
    const pipeline::ShaderBindingTableRegion& missRegion,
    const pipeline::ShaderBindingTableRegion& hitGroupRegion,
    const pipeline::ShaderBindingTableRegion& callableRegion
) noexcept
    : m_sbtBuffer(std::move(sbtBuffer))
    , m_rayGenRegion(rayGenRegion)
    , m_missRegion(missRegion)
    , m_hitGroupRegion(hitGroupRegion)
    , m_callableRegion(callableRegion)
{}

}   // namespace gp::rhi::vulkan
