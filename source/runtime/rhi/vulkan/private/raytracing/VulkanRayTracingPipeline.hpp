// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/RayTracingPipelineState.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/VulkanResourceServices.hpp"
#include "RHIVulkan.hpp"
#include "shaders/RayCallableShader.hpp"
#include "shaders/RayGenShader.hpp"
#include "shaders/RayHitGroupShader.hpp"
#include "shaders/RayMissShader.hpp"
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep

namespace gp::rhi::vulkan
{

/// @brief Creates a `VkShaderModule` from raw SPIR-V bytecode (`0x07230203` magic).
/// @param[in] device Logical Vulkan device.
/// @param[in] code Raw SPIR-V bytes (must be a non-empty multiple of 4 bytes).
/// @return Created `VkShaderModule`, or `VK_NULL_HANDLE` on failure.
[[nodiscard]] VkShaderModule
    createVulkanRayTracingShaderModule(const VulkanDevice& device, gp::ConstVectorView<gp::UInt8> code) noexcept;

/// @brief Vulkan ray-generation shader holding a `VkShaderModule`.
class GP_RHI_VULKAN_API VulkanRayGenShader final : public shader::RayGenShader
{
public:
    VulkanRayGenShader(const VulkanDevice& device, gp::ConstVectorView<gp::UInt8> code) noexcept;
    virtual ~VulkanRayGenShader() noexcept override;

    [[nodiscard]] VkShaderModule getModule() const noexcept
    {
        return m_module;
    }

private:
    const VulkanDevice& m_device;
    VkShaderModule m_module{ VK_NULL_HANDLE };
};

/// @brief Vulkan ray-miss shader holding a `VkShaderModule`.
class GP_RHI_VULKAN_API VulkanRayMissShader final : public shader::RayMissShader
{
public:
    VulkanRayMissShader(const VulkanDevice& device, gp::ConstVectorView<gp::UInt8> code) noexcept;
    virtual ~VulkanRayMissShader() noexcept override;

    [[nodiscard]] VkShaderModule getModule() const noexcept
    {
        return m_module;
    }

private:
    const VulkanDevice& m_device;
    VkShaderModule m_module{ VK_NULL_HANDLE };
};

/// @brief Vulkan ray hit-group shader (closest-hit module) holding a `VkShaderModule`.
class GP_RHI_VULKAN_API VulkanRayHitGroupShader final : public shader::RayHitGroupShader
{
public:
    VulkanRayHitGroupShader(const VulkanDevice& device, gp::ConstVectorView<gp::UInt8> code) noexcept;
    virtual ~VulkanRayHitGroupShader() noexcept override;

    [[nodiscard]] VkShaderModule getModule() const noexcept
    {
        return m_module;
    }

private:
    const VulkanDevice& m_device;
    VkShaderModule m_module{ VK_NULL_HANDLE };
};

/// @brief Vulkan ray-callable shader holding a `VkShaderModule`.
class GP_RHI_VULKAN_API VulkanRayCallableShader final : public shader::RayCallableShader
{
public:
    VulkanRayCallableShader(const VulkanDevice& device, gp::ConstVectorView<gp::UInt8> code) noexcept;
    virtual ~VulkanRayCallableShader() noexcept override;

    [[nodiscard]] VkShaderModule getModule() const noexcept
    {
        return m_module;
    }

private:
    const VulkanDevice& m_device;
    VkShaderModule m_module{ VK_NULL_HANDLE };
};

/// @brief Vulkan hardware ray-tracing pipeline (`VK_KHR_ray_tracing_pipeline`).
class GP_RHI_VULKAN_API VulkanRayTracingPipelineState final : public pipeline::RayTracingPipelineState
{
public:
    VulkanRayTracingPipelineState(
        const VulkanResourceServices& services, const pipeline::RayTracingPipelineStateDesc& desc
    ) noexcept;
    virtual ~VulkanRayTracingPipelineState() noexcept override;

    [[nodiscard]] VkPipeline getPipeline() const noexcept
    {
        return m_pipeline;
    }

    [[nodiscard]] VkPipelineLayout getPipelineLayout() const noexcept
    {
        return m_pipelineLayout;
    }

    [[nodiscard]] gp::UInt32 getMissGroupCount() const noexcept
    {
        return m_missGroupCount;
    }

    [[nodiscard]] gp::UInt32 getHitGroupCount() const noexcept
    {
        return m_hitGroupCount;
    }

    [[nodiscard]] gp::UInt32 getCallableGroupCount() const noexcept
    {
        return m_callableGroupCount;
    }

    [[nodiscard]] gp::UInt32 getShaderGroupHandleAlignment() const noexcept
    {
        return m_handleAlignment;
    }

    /// @copydoc pipeline::RayTracingPipelineState::getShaderGroupHandleSize()
    [[nodiscard]] virtual gp::UInt32 getShaderGroupHandleSize() const noexcept override
    {
        return m_handleSize;
    }

    /// @copydoc pipeline::RayTracingPipelineState::getShaderGroupBaseAlignment()
    [[nodiscard]] virtual gp::UInt32 getShaderGroupBaseAlignment() const noexcept override
    {
        return m_baseAlignment;
    }

    /// @copydoc pipeline::RayTracingPipelineState::getShaderGroupCount()
    [[nodiscard]] virtual gp::UInt32 getShaderGroupCount() const noexcept override
    {
        return m_totalGroupCount;
    }

private:
    VulkanResourceServices m_services{};
    VkPipelineLayout m_pipelineLayout{ VK_NULL_HANDLE };
    VkPipeline m_pipeline{ VK_NULL_HANDLE };
    gp::UInt32 m_handleSize{ 0u };
    gp::UInt32 m_handleAlignment{ 0u };
    gp::UInt32 m_baseAlignment{ 0u };
    gp::UInt32 m_missGroupCount{ 0u };
    gp::UInt32 m_hitGroupCount{ 0u };
    gp::UInt32 m_callableGroupCount{ 0u };
    gp::UInt32 m_totalGroupCount{ 0u };
};

/// @brief Vulkan Shader Binding Table (SBT) backed by a `ShaderBindingTable` GPU buffer.
class GP_RHI_VULKAN_API VulkanShaderBindingTable final : public pipeline::ShaderBindingTable
{
public:
    VulkanShaderBindingTable(
        resource::BufferRef sbtBuffer,
        const pipeline::ShaderBindingTableRegion& rayGenRegion,
        const pipeline::ShaderBindingTableRegion& missRegion,
        const pipeline::ShaderBindingTableRegion& hitGroupRegion,
        const pipeline::ShaderBindingTableRegion& callableRegion
    ) noexcept;
    virtual ~VulkanShaderBindingTable() noexcept override = default;

    /// @copydoc pipeline::ShaderBindingTable::getRayGenRegion()
    [[nodiscard]] virtual pipeline::ShaderBindingTableRegion getRayGenRegion() const noexcept override
    {
        return m_rayGenRegion;
    }

    /// @copydoc pipeline::ShaderBindingTable::getMissRegion()
    [[nodiscard]] virtual pipeline::ShaderBindingTableRegion getMissRegion() const noexcept override
    {
        return m_missRegion;
    }

    /// @copydoc pipeline::ShaderBindingTable::getHitGroupRegion()
    [[nodiscard]] virtual pipeline::ShaderBindingTableRegion getHitGroupRegion() const noexcept override
    {
        return m_hitGroupRegion;
    }

    /// @copydoc pipeline::ShaderBindingTable::getCallableRegion()
    [[nodiscard]] virtual pipeline::ShaderBindingTableRegion getCallableRegion() const noexcept override
    {
        return m_callableRegion;
    }

private:
    resource::BufferRef m_sbtBuffer{};
    pipeline::ShaderBindingTableRegion m_rayGenRegion{};
    pipeline::ShaderBindingTableRegion m_missRegion{};
    pipeline::ShaderBindingTableRegion m_hitGroupRegion{};
    pipeline::ShaderBindingTableRegion m_callableRegion{};
};

}   // namespace gp::rhi::vulkan
