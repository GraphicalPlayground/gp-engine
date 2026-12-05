// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "descriptors/VulkanBindlessDescriptorManager.hpp"
#include "../views/VulkanViewTestFixture.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "descriptors/VulkanDescriptorSetLayoutCache.hpp"
#include "descriptors/VulkanPipelineLayout.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/VulkanDeferredDeletionQueue.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/BufferEnums.hpp"
#include "resources/TextureEnums.hpp"
#include "RHIPixelFormat.hpp"
#include "states/VulkanSamplerState.hpp"
#include "sync/VulkanSyncPoint.hpp"
#include "views/DescriptorHandle.hpp"
#include "views/ViewDesc.hpp"
#include "views/ViewEnums.hpp"
#include "views/VulkanShaderResourceView.hpp"
#include "views/VulkanUnorderedAccessView.hpp"
#include "views/VulkanViewEnums.hpp"
#include "VulkanThirdParty.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rhi::vulkan::tests
{

namespace
{

using Binding = VulkanBindlessDescriptorManager::Binding;

class VulkanBindlessDescriptorManagerLiveTest : public VulkanViewLiveTest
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
    EXPECT_EQ(
        VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::AccelerationStructure),
        Binding::AccelerationStructure
    );
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::CBV), Binding::Count);
    EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(view::DescriptorType::Invalid), Binding::Count);
    EXPECT_GT(VulkanBindlessDescriptorManager::getCapacity(Binding::AccelerationStructure), 0u);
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
    EXPECT_GT(manager.getActiveCapacity(Binding::Sampler), 0u);
    EXPECT_GT(manager.getActiveCapacity(Binding::SampledImage), 0u);
    EXPECT_GT(manager.getActiveCapacity(Binding::StorageImage), 0u);
    EXPECT_GT(manager.getActiveCapacity(Binding::StorageBuffer), 0u);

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

TEST_F(VulkanBindlessDescriptorManagerLiveTest, FrameDeferredFreeDelaysRecyclingUntilQueueRetires)
{
    VulkanDeferredDeletionQueue deletionQueue(*m_device, *m_deviceMemoryManager, *m_memoryManager);
    VulkanBindlessDescriptorManager manager(*m_device, &deletionQueue);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }

    const view::DescriptorHandle first = manager.allocate(view::DescriptorType::TextureSRV);
    ASSERT_TRUE(first.isValid());
    const gp::UInt32 firstIndex = first.getIndex();

    // Freeing into the deferred deletion queue must not recycle the slot while GPU work may still reference it.
    manager.free(first);
    const view::DescriptorHandle whileQueued = manager.allocate(view::DescriptorType::TextureSRV);
    ASSERT_TRUE(whileQueued.isValid());
    EXPECT_NE(whileQueued.getIndex(), firstIndex);

    // Harvest the queued free behind an unsignaled GPU sync point; the slot must remain held until completion.
    const VulkanSyncPointRef syncPoint = VulkanSyncPoint::create(VulkanSyncPointType::GPUAndCPU);
    ASSERT_NE(syncPoint.get(), nullptr);
    deletionQueue.releaseResources(false, syncPoint, 1u);

    const view::DescriptorHandle whileInFlight = manager.allocate(view::DescriptorType::TextureSRV);
    ASSERT_TRUE(whileInFlight.isValid());
    EXPECT_NE(whileInFlight.getIndex(), firstIndex);

    // Once the GPU sync point completes and batches are processed, the slot returns to the allocator.
    syncPoint->signal();
    EXPECT_GE(deletionQueue.processCompletedBatches(false), 1u);

    const view::DescriptorHandle recycled = manager.allocate(view::DescriptorType::TextureSRV);
    ASSERT_TRUE(recycled.isValid());
    EXPECT_EQ(recycled.getIndex(), firstIndex);

    manager.free(recycled);
    manager.free(whileInFlight);
    manager.free(whileQueued);
    deletionQueue.releaseResources(true, nullptr, 2u);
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

TEST_F(VulkanBindlessDescriptorManagerLiveTest, SRVViewsPopulateAndRecycleBindlessSlots)
{
    VulkanBindlessDescriptorManager manager(*m_device, nullptr);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }
    m_services.bindlessManager = &manager;

    gp::UInt32 textureDefaultSlot = view::DescriptorHandle::kInvalidIndex;
    gp::UInt32 textureSrvSlot = view::DescriptorHandle::kInvalidIndex;
    gp::UInt32 structuredSrvSlot = view::DescriptorHandle::kInvalidIndex;
    gp::UInt32 typedSrvSlot = view::DescriptorHandle::kInvalidIndex;
    {
        const VulkanViewTestTextureRef texture = makeTexture2D(resource::TextureCreateFlags::ShaderResource);
        ASSERT_TRUE(texture->isValid());
        const view::DescriptorHandle defaultHandle = texture->getDefaultBindlessHandle();
        ASSERT_TRUE(defaultHandle.isValid());
        EXPECT_EQ(defaultHandle.getType(), view::DescriptorType::TextureSRV);
        textureDefaultSlot = defaultHandle.getIndex();

        const view::ViewDesc textureSrvDesc = view::ViewDesc::createTextureSRV()
                                                  .setDimensionFromTexture(texture.get())
                                                  .setFormat(PixelFormat::R8G8B8A8_UNorm)
                                                  .asViewDesc();
        const view::ShaderResourceViewRef textureSrv =
            createVulkanShaderResourceView(cmdList(), texture.get(), textureSrvDesc);
        ASSERT_NE(textureSrv.get(), nullptr);
        const view::DescriptorHandle textureSrvHandle = textureSrv->getBindlessHandle();
        ASSERT_TRUE(textureSrvHandle.isValid());
        EXPECT_EQ(textureSrvHandle.getType(), view::DescriptorType::TextureSRV);
        EXPECT_NE(textureSrvHandle.getIndex(), textureDefaultSlot);
        textureSrvSlot = textureSrvHandle.getIndex();

        const VulkanViewTestBufferRef structuredBuffer = makeBuffer(
            resource::BufferUsageFlags::Static | resource::BufferUsageFlags::StructuredBuffer |
                resource::BufferUsageFlags::ShaderResource,
            kBufferSize,
            16u
        );
        const view::ViewDesc structuredSrvDesc =
            view::ViewDesc::createBufferSRV().setTypeFromBuffer(structuredBuffer.get()).asViewDesc();
        const view::ShaderResourceViewRef structuredSrv =
            createVulkanShaderResourceView(cmdList(), structuredBuffer.get(), structuredSrvDesc);
        ASSERT_NE(structuredSrv.get(), nullptr);
        const view::DescriptorHandle structuredSrvHandle = structuredSrv->getBindlessHandle();
        ASSERT_TRUE(structuredSrvHandle.isValid());
        EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(structuredSrvHandle.getType()), Binding::StorageBuffer);
        structuredSrvSlot = structuredSrvHandle.getIndex();

        const VulkanViewTestBufferRef typedBuffer =
            makeBuffer(resource::BufferUsageFlags::Static | resource::BufferUsageFlags::ShaderResource);
        const view::ViewDesc typedSrvDesc = view::ViewDesc::createBufferSRV()
                                                .setType(view::BufferViewType::Typed)
                                                .setFormat(PixelFormat::R32_UInt)
                                                .asViewDesc();
        const view::ShaderResourceViewRef typedSrv =
            createVulkanShaderResourceView(cmdList(), typedBuffer.get(), typedSrvDesc);
        ASSERT_NE(typedSrv.get(), nullptr);
        const view::DescriptorHandle typedSrvHandle = typedSrv->getBindlessHandle();
        ASSERT_TRUE(typedSrvHandle.isValid());
        EXPECT_EQ(typedSrvHandle.getType(), view::DescriptorType::TypedBufferSRV);
        typedSrvSlot = typedSrvHandle.getIndex();
    }

    resource::ResourceDeletionQueue::flushPendingDeletes(true);
    m_services.bindlessManager = nullptr;

    // All released SRV slots are immediately reusable from their respective bindings.
    const view::DescriptorHandle reusedTex0 = manager.allocate(view::DescriptorType::TextureSRV);
    const view::DescriptorHandle reusedTex1 = manager.allocate(view::DescriptorType::TextureSRV);
    const view::DescriptorHandle reusedSsbo = manager.allocate(view::DescriptorType::BufferSRV);
    const view::DescriptorHandle reusedTyped = manager.allocate(view::DescriptorType::TypedBufferSRV);
    EXPECT_EQ(reusedTex0.getIndex(), textureDefaultSlot);
    EXPECT_EQ(reusedTex1.getIndex(), textureSrvSlot);
    EXPECT_EQ(reusedSsbo.getIndex(), structuredSrvSlot);
    EXPECT_EQ(reusedTyped.getIndex(), typedSrvSlot);

    manager.free(reusedTex0);
    manager.free(reusedTex1);
    manager.free(reusedSsbo);
    manager.free(reusedTyped);
}

TEST_F(VulkanBindlessDescriptorManagerLiveTest, UAVViewsPopulateAndRecycleBindlessSlots)
{
    VulkanBindlessDescriptorManager manager(*m_device, nullptr);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }
    m_services.bindlessManager = &manager;

    gp::UInt32 textureUavSlot = view::DescriptorHandle::kInvalidIndex;
    gp::UInt32 ssboUavSlot = view::DescriptorHandle::kInvalidIndex;
    gp::UInt32 typedUavSlot = view::DescriptorHandle::kInvalidIndex;
    {
        const VulkanViewTestTextureRef texture =
            makeTexture2D(resource::TextureCreateFlags::ShaderResource | resource::TextureCreateFlags::UAV);
        ASSERT_TRUE(texture->isValid());
        const view::ViewDesc textureUavDesc = view::ViewDesc::createTextureUAV()
                                                  .setDimensionFromTexture(texture.get())
                                                  .setFormat(PixelFormat::R8G8B8A8_UNorm)
                                                  .asViewDesc();
        const view::UnorderedAccessViewRef textureUav =
            createVulkanUnorderedAccessView(cmdList(), texture.get(), textureUavDesc);
        ASSERT_NE(textureUav.get(), nullptr);
        const view::DescriptorHandle textureUavHandle = textureUav->getBindlessHandle();
        ASSERT_TRUE(textureUavHandle.isValid());
        EXPECT_EQ(textureUavHandle.getType(), view::DescriptorType::TextureUAV);
        textureUavSlot = textureUavHandle.getIndex();

        const VulkanViewTestBufferRef ssboBuffer = makeBuffer(
            resource::BufferUsageFlags::Static | resource::BufferUsageFlags::StructuredBuffer |
                resource::BufferUsageFlags::UnorderedAccess,
            kBufferSize,
            16u
        );
        const view::ViewDesc ssboUavDesc =
            view::ViewDesc::createBufferUAV().setTypeFromBuffer(ssboBuffer.get()).asViewDesc();
        const view::UnorderedAccessViewRef ssboUav =
            createVulkanUnorderedAccessView(cmdList(), ssboBuffer.get(), ssboUavDesc);
        ASSERT_NE(ssboUav.get(), nullptr);
        const view::DescriptorHandle ssboUavHandle = ssboUav->getBindlessHandle();
        ASSERT_TRUE(ssboUavHandle.isValid());
        EXPECT_EQ(ssboUavHandle.getType(), view::DescriptorType::BufferUAV);
        EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(ssboUavHandle.getType()), Binding::StorageBuffer);
        ssboUavSlot = ssboUavHandle.getIndex();

        const VulkanViewTestBufferRef typedBuffer =
            makeBuffer(resource::BufferUsageFlags::Static | resource::BufferUsageFlags::UnorderedAccess);
        const view::ViewDesc typedUavDesc = view::ViewDesc::createBufferUAV()
                                                .setType(view::BufferViewType::Typed)
                                                .setFormat(PixelFormat::R32_UInt)
                                                .asViewDesc();
        const view::UnorderedAccessViewRef typedUav =
            createVulkanUnorderedAccessView(cmdList(), typedBuffer.get(), typedUavDesc);
        ASSERT_NE(typedUav.get(), nullptr);
        const view::DescriptorHandle typedUavHandle = typedUav->getBindlessHandle();
        ASSERT_TRUE(typedUavHandle.isValid());
        EXPECT_EQ(typedUavHandle.getType(), view::DescriptorType::TypedBufferUAV);
        typedUavSlot = typedUavHandle.getIndex();
    }

    resource::ResourceDeletionQueue::flushPendingDeletes(true);
    m_services.bindlessManager = nullptr;

    const view::DescriptorHandle reusedTexUav = manager.allocate(view::DescriptorType::TextureUAV);
    const view::DescriptorHandle reusedSsboUav = manager.allocate(view::DescriptorType::BufferUAV);
    const view::DescriptorHandle reusedTypedUav = manager.allocate(view::DescriptorType::TypedBufferUAV);
    EXPECT_EQ(reusedTexUav.getIndex(), textureUavSlot);
    EXPECT_EQ(reusedSsboUav.getIndex(), ssboUavSlot);
    EXPECT_EQ(reusedTypedUav.getIndex(), typedUavSlot);

    manager.free(reusedTexUav);
    manager.free(reusedSsboUav);
    manager.free(reusedTypedUav);
}

TEST_F(VulkanBindlessDescriptorManagerLiveTest, AccelerationStructureTLASViewPopulatesAndRecyclesBindlessSlot)
{
    VulkanBindlessDescriptorManager manager(*m_device, nullptr);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }

    if (m_device->getOptionalExtensions().hasAccelerationStructure == 0u)
    {
        EXPECT_FALSE(manager.supportsAccelerationStructure());
        EXPECT_EQ(manager.getActiveCapacity(Binding::AccelerationStructure), 0u);
        EXPECT_FALSE(manager.allocate(view::DescriptorType::AccelerationStructure).isValid());
        return;
    }

    ASSERT_TRUE(manager.supportsAccelerationStructure());
    EXPECT_GT(manager.getActiveCapacity(Binding::AccelerationStructure), 0u);

    m_services.bindlessManager = &manager;
    gp::UInt32 tlasSlot = view::DescriptorHandle::kInvalidIndex;
    {
        const VulkanViewTestBufferRef tlasBuffer = makeBuffer(
            resource::BufferUsageFlags::AccelerationStructure | resource::BufferUsageFlags::ShaderResource, 4096u, 0u
        );
        ASSERT_NE(tlasBuffer->getHandle(), static_cast<VkBuffer>(VK_NULL_HANDLE));

        VulkanView tlasView(m_services, view::DescriptorType::AccelerationStructure);
        tlasView.initAsAccelerationStructureView(allocator::ContextArray{}, *tlasBuffer, 0u, 4096u);

        ASSERT_EQ(tlasView.getViewKind(), VulkanViewKind::AccelerationStructure);
        ASSERT_NE(
            tlasView.getAccelerationStructureView().handle, static_cast<VkAccelerationStructureKHR>(VK_NULL_HANDLE)
        );

        const view::DescriptorHandle handle = tlasView.getBindlessHandle();
        ASSERT_TRUE(handle.isValid());
        EXPECT_EQ(handle.getType(), view::DescriptorType::AccelerationStructure);
        EXPECT_EQ(VulkanBindlessDescriptorManager::getBinding(handle.getType()), Binding::AccelerationStructure);
        tlasSlot = handle.getIndex();
    }

    resource::ResourceDeletionQueue::flushPendingDeletes(true);
    m_services.bindlessManager = nullptr;

    const view::DescriptorHandle reusedTlas = manager.allocate(view::DescriptorType::AccelerationStructure);
    ASSERT_TRUE(reusedTlas.isValid());
    EXPECT_EQ(reusedTlas.getIndex(), tlasSlot);
    manager.free(reusedTlas);
}

TEST_F(VulkanBindlessDescriptorManagerLiveTest, PipelineLayoutAppendsBindlessHeapAtSetIndex5)
{
    VulkanBindlessDescriptorManager manager(*m_device, nullptr);
    if (!manager.initialize())
    {
        GTEST_SKIP() << "Device cannot host the bindless heap.";
    }

    VulkanDescriptorSetLayoutCache layoutCache(*m_device);
    VulkanPipelineLayout pipelineLayout(*m_device, false, false, nullptr, &manager);
    ASSERT_TRUE(pipelineLayout.compile(layoutCache));
    EXPECT_NE(pipelineLayout.getPipelineLayout(), static_cast<VkPipelineLayout>(VK_NULL_HANDLE));
}

}   // namespace gp::rhi::vulkan::tests
