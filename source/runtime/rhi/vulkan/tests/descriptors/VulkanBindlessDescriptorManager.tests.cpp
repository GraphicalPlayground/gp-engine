// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "descriptors/VulkanBindlessDescriptorManager.hpp"
#include "../resources/VulkanResourceTestFakes.hpp"
#include "CoreMinimal.hpp"                     // IWYU pragma: keep
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "states/VulkanSamplerState.hpp"
#include "views/DescriptorHandle.hpp"
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rhi::vulkan::tests
{

namespace
{

using Binding = VulkanBindlessDescriptorManager::Binding;

class VulkanBindlessDescriptorManagerLiveTest : public VulkanResourceLiveTest
{};

}   // namespace

TEST(VulkanBindlessDescriptorManagerTest, DescriptorTypesMapToTheirHeapBinding)
{
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::Sampler), Binding::Sampler);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::TextureSRV), Binding::SampledImage);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::TextureUAV), Binding::StorageImage);
    EXPECT_EQ(
        VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::TypedBufferSRV), Binding::UniformTexelBuffer
    );
    EXPECT_EQ(
        VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::TypedBufferUAV), Binding::StorageTexelBuffer
    );
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::BufferSRV), Binding::StorageBuffer);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::BufferUAV), Binding::StorageBuffer);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::CBV), Binding::Count);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::Invalid), Binding::Count);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getCapacity(Binding::Count), 0u);
}

TEST_F(VulkanBindlessDescriptorManagerLiveTest, SlotsAreAllocatedWrittenAndRecycled)
{
    VulkanBindlessDescriptorManager manager(*m_device, nullptr);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }
    EXPECT_NE(manager.getSetLayout(), static_cast<VkDescriptorSetLayout>(VK_NULL_HANDLE));
    EXPECT_NE(manager.getEmptySetLayout(), static_cast<VkDescriptorSetLayout>(VK_NULL_HANDLE));

    const view::DescriptorHandle first = manager.allocate(view::DescriptorType::TextureSRV);
    const view::DescriptorHandle second = manager.allocate(view::DescriptorType::TextureSRV);
    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());
    EXPECT_NE(first.getIndex(), second.getIndex());
    EXPECT_FALSE(manager.allocate(view::DescriptorType::CBV).isValid());

    // Without a deletion queue the slot returns immediately and is handed out again.
    manager.free(first);
    const view::DescriptorHandle reused = manager.allocate(view::DescriptorType::TextureSRV);
    EXPECT_EQ(reused.getIndex(), first.getIndex());
    manager.free(reused);
    manager.free(second);
}

TEST_F(VulkanBindlessDescriptorManagerLiveTest, SamplerOwnsASlotForItsLifetime)
{
    VulkanBindlessDescriptorManager manager(*m_device, nullptr);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }

    VkSamplerCreateInfo createInfo;
    VulkanSamplerState::setupSamplerCreateInfo(pipeline::SamplerStateDesc{}, *m_device, createInfo);
    gp::UInt32 slot = view::DescriptorHandle::kInvalidIndex;
    {
        const pipeline::SamplerStateRef sampler(
            new VulkanSamplerState(*m_device, createInfo, nullptr, false, &manager)
        );
        const view::DescriptorHandle handle = sampler->getBindlessHandle();
        ASSERT_TRUE(handle.isValid());
        EXPECT_EQ(handle.getType(), view::DescriptorType::Sampler);
        slot = handle.getIndex();
    }
    // RHI resources die through the deletion queue; flush it while the heap is still alive.
    resource::ResourceDeletionQueue::flushPendingDeletes(true);

    // The released slot is the first free one again.
    const view::DescriptorHandle next = manager.allocate(view::DescriptorType::Sampler);
    EXPECT_EQ(next.getIndex(), slot);
    manager.free(next);
}

}   // namespace gp::rhi::vulkan::tests
