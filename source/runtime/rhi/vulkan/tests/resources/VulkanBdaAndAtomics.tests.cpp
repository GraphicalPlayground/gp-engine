// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/arrays/Array.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "device/VulkanDevice.hpp"
#include "loader/VulkanCommandWrappers.hpp"
#include "memory/Memory.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/BufferEnums.hpp"
#include "resources/VulkanBuffer.hpp"
#include "VulkanCommon.hpp"
#include "VulkanConfiguration.hpp"
#include "VulkanResourceTestFakes.hpp"
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rhi::vulkan::tests
{

namespace
{

constexpr gp::UInt32 kThreadCount = 64u;
constexpr gp::UInt64 kXorMask = 0xA5A5A5A55A5A5A5AULL;

/// @brief Uniform control block passing source and destination 64-bit Buffer Device Addresses to the compute shader.
struct BdaAtomicControl final
{
    gp::UInt64 srcAddress{ 0u };
    gp::UInt64 dstAddress{ 0u };
};

/// @brief Precompiled SPIR-V 1.5 (`-T cs_6_6 -E mainCS -spirv -fspv-target-env=vulkan1.2`) compute shader:
///        loads `uint64_t` via `vk::RawBufferLoad` from `gControl.srcAddress + tid * 8`,
///        stores `val ^ 0xA5A5A5A55A5A5A5AULL` via `vk::RawBufferStore` to `gControl.dstAddress + tid * 8`,
///        and executes 64-bit `InterlockedMax(gAtomicOut[0], val)`.
constexpr gp::Array<gp::UInt32, 315u> kBdaAtomicComputeSpirv{
    0x07230203u, 0x00010500u, 0x000E0000u, 0x0000002Cu, 0x00000000u, 0x00020011u, 0x00000001u, 0x00020011u, 0x0000000Bu,
    0x00020011u, 0x000014E3u, 0x00020011u, 0x0000000Cu, 0x0003000Eu, 0x000014E4u, 0x00000001u, 0x0008000Fu, 0x00000005u,
    0x00000001u, 0x6E69616Du, 0x00005343u, 0x00000002u, 0x00000003u, 0x00000004u, 0x00060010u, 0x00000001u, 0x00000011u,
    0x00000040u, 0x00000001u, 0x00000001u, 0x00030003u, 0x00000005u, 0x00000294u, 0x000C0005u, 0x00000005u, 0x65707974u,
    0x6E6F432Eu, 0x6E617473u, 0x66754274u, 0x2E726566u, 0x41616442u, 0x696D6F74u, 0x6E6F4363u, 0x6C6F7274u, 0x00000000u,
    0x00060006u, 0x00000005u, 0x00000000u, 0x41637273u, 0x65726464u, 0x00007373u, 0x00060006u, 0x00000005u, 0x00000001u,
    0x41747364u, 0x65726464u, 0x00007373u, 0x00050005u, 0x00000003u, 0x6E6F4367u, 0x6C6F7274u, 0x00000000u, 0x000A0005u,
    0x00000006u, 0x65707974u, 0x5357522Eu, 0x63757274u, 0x65727574u, 0x66754264u, 0x2E726566u, 0x746E6975u, 0x00003436u,
    0x00050005u, 0x00000004u, 0x6F744167u, 0x4F63696Du, 0x00007475u, 0x00040005u, 0x00000001u, 0x6E69616Du, 0x00005343u,
    0x00040047u, 0x00000002u, 0x0000000Bu, 0x0000001Cu, 0x00040047u, 0x00000003u, 0x00000022u, 0x00000000u, 0x00040047u,
    0x00000003u, 0x00000021u, 0x00000000u, 0x00040047u, 0x00000004u, 0x00000022u, 0x00000000u, 0x00040047u, 0x00000004u,
    0x00000021u, 0x00000001u, 0x00050048u, 0x00000005u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00050048u, 0x00000005u,
    0x00000001u, 0x00000023u, 0x00000008u, 0x00030047u, 0x00000005u, 0x00000002u, 0x00040047u, 0x00000007u, 0x00000006u,
    0x00000008u, 0x00050048u, 0x00000006u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00030047u, 0x00000006u, 0x00000002u,
    0x00040015u, 0x00000008u, 0x00000020u, 0x00000001u, 0x0004002Bu, 0x00000008u, 0x00000009u, 0x00000000u, 0x00040015u,
    0x0000000Au, 0x00000040u, 0x00000000u, 0x0005002Bu, 0x0000000Au, 0x0000000Bu, 0x00000008u, 0x00000000u, 0x0004002Bu,
    0x00000008u, 0x0000000Cu, 0x00000001u, 0x0005002Bu, 0x0000000Au, 0x0000000Du, 0x5A5A5A5Au, 0xA5A5A5A5u, 0x00040015u,
    0x0000000Eu, 0x00000020u, 0x00000000u, 0x0004002Bu, 0x0000000Eu, 0x0000000Fu, 0x00000000u, 0x0004001Eu, 0x00000005u,
    0x0000000Au, 0x0000000Au, 0x00040020u, 0x00000010u, 0x00000002u, 0x00000005u, 0x0003001Du, 0x00000007u, 0x0000000Au,
    0x0003001Eu, 0x00000006u, 0x00000007u, 0x00040020u, 0x00000011u, 0x0000000Cu, 0x00000006u, 0x00040017u, 0x00000012u,
    0x0000000Eu, 0x00000003u, 0x00040020u, 0x00000013u, 0x00000001u, 0x00000012u, 0x00020013u, 0x00000014u, 0x00030021u,
    0x00000015u, 0x00000014u, 0x00040020u, 0x00000016u, 0x00000002u, 0x0000000Au, 0x00040020u, 0x00000017u, 0x000014E5u,
    0x0000000Au, 0x00040020u, 0x00000018u, 0x0000000Cu, 0x0000000Au, 0x0004002Bu, 0x0000000Eu, 0x00000019u, 0x00000001u,
    0x0004003Bu, 0x00000010u, 0x00000003u, 0x00000002u, 0x0004003Bu, 0x00000011u, 0x00000004u, 0x0000000Cu, 0x0004003Bu,
    0x00000013u, 0x00000002u, 0x00000001u, 0x00040020u, 0x0000001Au, 0x00000001u, 0x0000000Eu, 0x00050036u, 0x00000014u,
    0x00000001u, 0x00000000u, 0x00000015u, 0x000200F8u, 0x0000001Bu, 0x00050041u, 0x0000001Au, 0x0000001Cu, 0x00000002u,
    0x00000009u, 0x0004003Du, 0x0000000Eu, 0x0000001Du, 0x0000001Cu, 0x00040071u, 0x0000000Au, 0x0000001Eu, 0x0000001Du,
    0x00050084u, 0x0000000Au, 0x0000001Fu, 0x0000001Eu, 0x0000000Bu, 0x00050041u, 0x00000016u, 0x00000020u, 0x00000003u,
    0x00000009u, 0x0004003Du, 0x0000000Au, 0x00000021u, 0x00000020u, 0x00050080u, 0x0000000Au, 0x00000022u, 0x00000021u,
    0x0000001Fu, 0x0004007Cu, 0x00000017u, 0x00000023u, 0x00000022u, 0x0006003Du, 0x0000000Au, 0x00000024u, 0x00000023u,
    0x00000002u, 0x00000008u, 0x00050041u, 0x00000016u, 0x00000025u, 0x00000003u, 0x0000000Cu, 0x0004003Du, 0x0000000Au,
    0x00000026u, 0x00000025u, 0x00050080u, 0x0000000Au, 0x00000027u, 0x00000026u, 0x0000001Fu, 0x000500C6u, 0x0000000Au,
    0x00000028u, 0x00000024u, 0x0000000Du, 0x0004007Cu, 0x00000017u, 0x00000029u, 0x00000027u, 0x0005003Eu, 0x00000029u,
    0x00000028u, 0x00000002u, 0x00000008u, 0x00060041u, 0x00000018u, 0x0000002Au, 0x00000004u, 0x00000009u, 0x0000000Fu,
    0x000700EFu, 0x0000000Au, 0x0000002Bu, 0x0000002Au, 0x00000019u, 0x0000000Fu, 0x00000024u, 0x000100FDu, 0x00010038u,
};

using VulkanBdaTestBufferRef = gp::RefCountedPtr<VulkanBuffer>;

class VulkanBdaAndAtomicsLiveTest : public VulkanResourceLiveTest
{};

}   // namespace

TEST_F(VulkanBdaAndAtomicsLiveTest, BaseBufferGetDeviceAddressReturnsNonZeroDistinctAddresses)
{
    if (m_device->getOptionalExtensions().hasBufferDeviceAddress == 0u)
    {
        GTEST_SKIP() << "Device lacks Buffer Device Address support.";
    }

    const resource::BufferUsageFlags usage = resource::BufferUsageFlags::Dynamic |
                                             resource::BufferUsageFlags::ShaderDeviceAddress |
                                             resource::BufferUsageFlags::ByteAddressBuffer;
    const VulkanBdaTestBufferRef bufA(
        new VulkanBuffer(m_services, resource::BufferCreateDesc::create("BdaBufA", 256u, 0u, usage))
    );
    const VulkanBdaTestBufferRef bufB(
        new VulkanBuffer(m_services, resource::BufferCreateDesc::create("BdaBufB", 256u, 0u, usage))
    );

    const resource::Buffer* const baseA = bufA.get();
    const resource::Buffer* const baseB = bufB.get();
    const gp::UInt64 addrA = baseA->getDeviceAddress();
    const gp::UInt64 addrB = baseB->getDeviceAddress();

    EXPECT_NE(addrA, 0u);
    EXPECT_NE(addrB, 0u);
    EXPECT_NE(addrA, addrB);
    EXPECT_EQ(addrA, bufA->getDeviceAddress());
    EXPECT_EQ(addrB, bufB->getDeviceAddress());
}

TEST_F(VulkanBdaAndAtomicsLiveTest, ComputeShaderExecutesBdaLoadStoreAnd64BitInterlockedMax)
{
    const OptionalVulkanDeviceExtensions& exts = m_device->getOptionalExtensions();
    if ((exts.hasBufferDeviceAddress == 0u) || (exts.hasKHRShaderAtomicInt64 == 0u))
    {
        GTEST_SKIP() << "Device lacks Buffer Device Address or 64-bit buffer atomics.";
    }

    const VkDevice device = m_device->getHandle();
    const gp::Int32 queueFamily = m_device->getQueueFamilyIndices().graphicsFamily;
    const VkQueue queue = m_device->getQueueHandle(VulkanQueueType::Graphics);
    ASSERT_GE(queueFamily, 0);
    ASSERT_NE(queue, static_cast<VkQueue>(VK_NULL_HANDLE));

    // Create host-visible BDA source, destination, 64-bit atomic output, and uniform control buffers.
    const resource::BufferUsageFlags bdaUsage =
        resource::BufferUsageFlags::Dynamic | resource::BufferUsageFlags::KeepCPUAccessible |
        resource::BufferUsageFlags::ShaderDeviceAddress | resource::BufferUsageFlags::ByteAddressBuffer;
    const resource::BufferUsageFlags atomicUsage =
        resource::BufferUsageFlags::Dynamic | resource::BufferUsageFlags::KeepCPUAccessible |
        resource::BufferUsageFlags::StructuredBuffer | resource::BufferUsageFlags::UnorderedAccess;
    const resource::BufferUsageFlags controlUsage = resource::BufferUsageFlags::Dynamic |
                                                    resource::BufferUsageFlags::KeepCPUAccessible |
                                                    resource::BufferUsageFlags::UniformBuffer;

    const gp::UInt32 dataBytes = kThreadCount * static_cast<gp::UInt32>(sizeof(gp::UInt64));
    const VulkanBdaTestBufferRef srcBuffer(
        new VulkanBuffer(m_services, resource::BufferCreateDesc::create("BdaSrc", dataBytes, 0u, bdaUsage))
    );
    const VulkanBdaTestBufferRef dstBuffer(
        new VulkanBuffer(m_services, resource::BufferCreateDesc::create("BdaDst", dataBytes, 0u, bdaUsage))
    );
    const VulkanBdaTestBufferRef atomicBuffer(new VulkanBuffer(
        m_services,
        resource::BufferCreateDesc::create("Atomic64Out", sizeof(gp::UInt64), sizeof(gp::UInt64), atomicUsage)
    ));
    const VulkanBdaTestBufferRef controlBuffer(new VulkanBuffer(
        m_services, resource::BufferCreateDesc::create("BdaControl", sizeof(BdaAtomicControl), 0u, controlUsage)
    ));

    ASSERT_NE(srcBuffer->getCurrentHostPointer(), nullptr);
    ASSERT_NE(dstBuffer->getCurrentHostPointer(), nullptr);
    ASSERT_NE(atomicBuffer->getCurrentHostPointer(), nullptr);
    ASSERT_NE(controlBuffer->getCurrentHostPointer(), nullptr);
    ASSERT_NE(srcBuffer->getDeviceAddress(), 0u);
    ASSERT_NE(dstBuffer->getDeviceAddress(), 0u);

    // Populate 64 competing 64-bit `(depth << 32) | payload` values; track the true maximum.
    gp::Array<gp::UInt64, kThreadCount> srcValues{};
    gp::UInt64 expectedMax = 0u;
    for (gp::UInt32 i = 0u; i < kThreadCount; ++i)
    {
        const gp::UInt64 depthKey = static_cast<gp::UInt64>((i * 17u + 13u) % kThreadCount) + 0x3F000000ULL;
        const gp::UInt64 packed = (depthKey << 32u) | (0xCAFE0000ULL + static_cast<gp::UInt64>(i));
        srcValues[i] = packed;
        if (packed > expectedMax)
        {
            expectedMax = packed;
        }
    }
    gp::memory::copyMemory(srcBuffer->getCurrentHostPointer(), srcValues.data(), dataBytes);
    gp::memory::setMemory(dstBuffer->getCurrentHostPointer(), 0, dataBytes);
    gp::memory::setMemory(atomicBuffer->getCurrentHostPointer(), 0, sizeof(gp::UInt64));

    const BdaAtomicControl control{ srcBuffer->getDeviceAddress(), dstBuffer->getDeviceAddress() };
    gp::memory::copyMemory(controlBuffer->getCurrentHostPointer(), &control, sizeof(control));

    // Create shader module, descriptor set layout, pipeline layout, and compute pipeline.
    VkShaderModule shaderModule = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo moduleInfo;
    zeroVulkanStruct(moduleInfo, VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    moduleInfo.codeSize = kBdaAtomicComputeSpirv.size() * sizeof(gp::UInt32);
    moduleInfo.pCode = kBdaAtomicComputeSpirv.data();
    ASSERT_EQ(vkCreateShaderModule(device, &moduleInfo, GP_VULKAN_CPU_ALLOCATOR, &shaderModule), VK_SUCCESS);

    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0].binding = 0u;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[0].descriptorCount = 1u;
    bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    bindings[1].binding = 1u;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1u;
    bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayoutCreateInfo setLayoutInfo;
    zeroVulkanStruct(setLayoutInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    setLayoutInfo.bindingCount = 2u;
    setLayoutInfo.pBindings = bindings;
    ASSERT_EQ(vkCreateDescriptorSetLayout(device, &setLayoutInfo, GP_VULKAN_CPU_ALLOCATOR, &setLayout), VK_SUCCESS);

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayoutCreateInfo pipelineLayoutInfo;
    zeroVulkanStruct(pipelineLayoutInfo, VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pipelineLayoutInfo.setLayoutCount = 1u;
    pipelineLayoutInfo.pSetLayouts = &setLayout;
    ASSERT_EQ(
        vkCreatePipelineLayout(device, &pipelineLayoutInfo, GP_VULKAN_CPU_ALLOCATOR, &pipelineLayout), VK_SUCCESS
    );

    VkComputePipelineCreateInfo pipelineInfo;
    zeroVulkanStruct(pipelineInfo, VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
    pipelineInfo.stage =
        zeroVulkanStruct<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineInfo.stage.module = shaderModule;
    pipelineInfo.stage.pName = "mainCS";
    pipelineInfo.layout = pipelineLayout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    ASSERT_EQ(
        vkCreateComputePipelines(device, VK_NULL_HANDLE, 1u, &pipelineInfo, GP_VULKAN_CPU_ALLOCATOR, &pipeline),
        VK_SUCCESS
    );

    // Allocate and write descriptor set.
    VkDescriptorPoolSize poolSizes[2]{};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    poolSizes[0].descriptorCount = 1u;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSizes[1].descriptorCount = 1u;

    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorPoolCreateInfo poolInfo;
    zeroVulkanStruct(poolInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    poolInfo.maxSets = 1u;
    poolInfo.poolSizeCount = 2u;
    poolInfo.pPoolSizes = poolSizes;
    ASSERT_EQ(vkCreateDescriptorPool(device, &poolInfo, GP_VULKAN_CPU_ALLOCATOR, &descriptorPool), VK_SUCCESS);

    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo allocInfo;
    zeroVulkanStruct(allocInfo, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.descriptorSetCount = 1u;
    allocInfo.pSetLayouts = &setLayout;
    ASSERT_EQ(vkAllocateDescriptorSets(device, &allocInfo, &descriptorSet), VK_SUCCESS);

    VkDescriptorBufferInfo controlDesc{};
    controlDesc.buffer = controlBuffer->getHandle();
    controlDesc.offset = controlBuffer->getOffset();
    controlDesc.range = sizeof(BdaAtomicControl);

    VkDescriptorBufferInfo atomicDesc{};
    atomicDesc.buffer = atomicBuffer->getHandle();
    atomicDesc.offset = atomicBuffer->getOffset();
    atomicDesc.range = sizeof(gp::UInt64);

    VkWriteDescriptorSet writes[2]{};
    zeroVulkanStruct(writes[0], VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[0].dstSet = descriptorSet;
    writes[0].dstBinding = 0u;
    writes[0].descriptorCount = 1u;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].pBufferInfo = &controlDesc;

    zeroVulkanStruct(writes[1], VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[1].dstSet = descriptorSet;
    writes[1].dstBinding = 1u;
    writes[1].descriptorCount = 1u;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].pBufferInfo = &atomicDesc;
    vkUpdateDescriptorSets(device, 2u, writes, 0u, nullptr);

    // Record and submit compute dispatch.
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo cmdPoolInfo;
    zeroVulkanStruct(cmdPoolInfo, VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    cmdPoolInfo.queueFamilyIndex = static_cast<gp::UInt32>(queueFamily);
    ASSERT_EQ(vkCreateCommandPool(device, &cmdPoolInfo, GP_VULKAN_CPU_ALLOCATOR, &commandPool), VK_SUCCESS);

    VkCommandBuffer cmdBuf = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cmdAllocInfo;
    zeroVulkanStruct(cmdAllocInfo, VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    cmdAllocInfo.commandPool = commandPool;
    cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAllocInfo.commandBufferCount = 1u;
    ASSERT_EQ(vkAllocateCommandBuffers(device, &cmdAllocInfo, &cmdBuf), VK_SUCCESS);

    VkCommandBufferBeginInfo beginInfo;
    zeroVulkanStruct(beginInfo, VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    ASSERT_EQ(vkBeginCommandBuffer(cmdBuf, &beginInfo), VK_SUCCESS);

    vkCmdBindPipeline(cmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(
        cmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0u, 1u, &descriptorSet, 0u, nullptr
    );
    vkCmdDispatch(cmdBuf, 1u, 1u, 1u);

    VkMemoryBarrier hostBarrier;
    zeroVulkanStruct(hostBarrier, VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    hostBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    hostBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(
        cmdBuf,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT,
        0u,
        1u,
        &hostBarrier,
        0u,
        nullptr,
        0u,
        nullptr
    );
    ASSERT_EQ(vkEndCommandBuffer(cmdBuf), VK_SUCCESS);

    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fenceInfo;
    zeroVulkanStruct(fenceInfo, VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    ASSERT_EQ(vkCreateFence(device, &fenceInfo, GP_VULKAN_CPU_ALLOCATOR, &fence), VK_SUCCESS);

    VkSubmitInfo submitInfo;
    zeroVulkanStruct(submitInfo, VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submitInfo.commandBufferCount = 1u;
    submitInfo.pCommandBuffers = &cmdBuf;
    ASSERT_EQ(vkQueueSubmit(queue, 1u, &submitInfo, fence), VK_SUCCESS);
    ASSERT_EQ(vkWaitForFences(device, 1u, &fence, VK_TRUE, 5000000000ULL), VK_SUCCESS);

    // Verify BDA read/write results and 64-bit InterlockedMax winner.
    gp::Array<gp::UInt64, kThreadCount> dstValues{};
    gp::memory::copyMemory(dstValues.data(), dstBuffer->getCurrentHostPointer(), dataBytes);
    for (gp::UInt32 i = 0u; i < kThreadCount; ++i)
    {
        EXPECT_EQ(dstValues[i], srcValues[i] ^ kXorMask) << "Mismatch at index " << i;
    }

    gp::UInt64 atomicResult = 0u;
    gp::memory::copyMemory(&atomicResult, atomicBuffer->getCurrentHostPointer(), sizeof(gp::UInt64));
    EXPECT_EQ(atomicResult, expectedMax);

    // Cleanup native handles before buffers are destroyed.
    vkDestroyFence(device, fence, GP_VULKAN_CPU_ALLOCATOR);
    vkDestroyCommandPool(device, commandPool, GP_VULKAN_CPU_ALLOCATOR);
    vkDestroyDescriptorPool(device, descriptorPool, GP_VULKAN_CPU_ALLOCATOR);
    vkDestroyPipeline(device, pipeline, GP_VULKAN_CPU_ALLOCATOR);
    vkDestroyPipelineLayout(device, pipelineLayout, GP_VULKAN_CPU_ALLOCATOR);
    vkDestroyDescriptorSetLayout(device, setLayout, GP_VULKAN_CPU_ALLOCATOR);
    vkDestroyShaderModule(device, shaderModule, GP_VULKAN_CPU_ALLOCATOR);
}

}   // namespace gp::rhi::vulkan::tests
