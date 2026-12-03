// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "allocators/TransientResourceAllocator.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ResourceDeletionQueue.hpp"
#include "CoreMinimal.hpp"                // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "device/VulkanDynamicRHIModule.hpp"
#include "logging/ILogSink.hpp"
#include "logging/Logger.hpp"
#include "maths/color/Color.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/VulkanBuffer.hpp"
#include "sync/SyncEnums.hpp"
#include "sync/Transition.hpp"
#include "sync/TransitionDesc.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::rhi::vulkan::tests
{

namespace
{

constexpr gp::Int32 kExtent = 16;

/// @brief Counts error-level `LogVulkanRHI` records, where validation-layer messages are routed.
class VulkanErrorCountingSink final : public gp::log::ILogSink
{
public:
    VulkanErrorCountingSink() noexcept
        : ILogSink(gp::log::LogLevel::Error)
    {}

    virtual void write(const gp::log::LogRecordView& record) noexcept override
    {
        if (record.categoryName == "LogVulkanRHI")
        {
            ++m_errorCount;
            m_lastMessage = gp::String(record.message);
        }
    }

    virtual void flush() noexcept override
    {}

    gp::UInt32 m_errorCount{ 0u };
    gp::String m_lastMessage{};
};

/// @brief Brings up Vulkan with the validation layer, wrapped in `ValidationRHI`, and creates a transient allocator.
class VulkanTransientResourceAllocatorTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_EQ(getDynamicRHI(), nullptr) << "A previous test leaked an active RHI.";

        VulkanDynamicRHIModule module{};
        if (!module.isSupported())
        {
            GTEST_SKIP() << "Vulkan backend unavailable on this host.";
        }

        setConsoleVariable("r.Vulkan.EnableValidation", "2");
        m_isSinkAttached = gp::log::Logger::instance().addSink(&m_vulkanErrors) == gp::log::LogResult::Success;

        DynamicRHI* const vulkanRHI = module.createRHI(FeatureLevel::Count);
        ASSERT_NE(vulkanRHI, nullptr);
        validation::g_rhiValidationBreakOnError = false;
        validation::g_rhiValidationDeduplicateErrors = false;
        validation::clearValidationFailures();
        rhiInit(new ValidationRHI(vulkanRHI));
        m_isActive = true;
        rhiPostInit();

        m_allocator = getDynamicRHI()->createTransientResourceAllocator();
        ASSERT_TRUE(m_allocator.isValid());
    }

    virtual void TearDown() override
    {
        if (m_isActive)
        {
            command::getImmediateCommandList().blockUntilGPUIdle(true);
            resource::ResourceDeletionQueue::flushPendingDeletes(true);
            m_allocator.reset();
            rhiExit();
            m_isActive = false;
        }
        if (m_isSinkAttached)
        {
            static_cast<void>(gp::log::Logger::instance().removeSink(&m_vulkanErrors));
        }
        setConsoleVariable("r.Vulkan.EnableValidation", "0");
        validation::clearValidationFailures();
    }

    static void setConsoleVariable(const gp::StringView name, const gp::StringView value) noexcept
    {
        gp::console::IConsoleVariable* const variable = gp::console::IConsoleManager::get().findConsoleVariable(name);
        if (variable != nullptr)
        {
            static_cast<void>(variable->setFromString(value));
        }
        static_cast<void>(gp::console::IConsoleManager::get().syncRenderThreadValues());
    }

    [[nodiscard]] static resource::TextureCreateDesc makeDesc(const gp::StringView name) noexcept
    {
        return resource::TextureCreateDesc::create2D(name, kExtent, kExtent, PixelFormat::R8G8B8A8_UNorm)
            .setFlags(resource::TextureCreateFlags::UAV | resource::TextureCreateFlags::ShaderResource);
    }

    /// @brief Records one transition with optional aliasing entries on the graphics pipeline.
    static void recordTransition(
        const sync::TransitionInfo& info, const gp::ConstVectorView<sync::TransientAliasingInfo> aliasing
    ) noexcept
    {
        const sync::TransitionCreateInfo createInfo(
            sync::PipelineStage::Graphics,
            sync::PipelineStage::Graphics,
            sync::TransitionCreateFlags::None,
            gp::ConstVectorView<sync::TransitionInfo>(&info, 1u),
            aliasing
        );
        const sync::Transition* const transition = sync::TransitionController::create(createInfo);
        ASSERT_NE(transition, nullptr);
        command::CommandListImmediate& cmdList = command::getImmediateCommandList();
        cmdList.beginTransition(transition);
        cmdList.endTransition(transition);
    }

    gp::UniquePtr<allocator::IRHITransientResourceAllocator> m_allocator{};
    VulkanErrorCountingSink m_vulkanErrors{};
    bool m_isActive{ false };
    bool m_isSinkAttached{ false };
};

}   // namespace

TEST_F(VulkanTransientResourceAllocatorTest, ReportsAliasingSupportAndPlacementRequirements)
{
    EXPECT_TRUE(getRHIGlobals().supportsTransientResourceAliasing);
    EXPECT_EQ(m_allocator->getHeapSize(), 128ull * 1024ull * 1024ull);
    EXPECT_EQ(m_allocator->getHeapCount(), 0u);

    const allocator::TransientAllocationRequirements requirements =
        m_allocator->getTextureRequirements(makeDesc("Probe"));
    EXPECT_GE(requirements.size, static_cast<gp::UInt64>(kExtent * kExtent * 4));
    EXPECT_GT(requirements.alignment, 0u);
    EXPECT_EQ(m_allocator->getHeapCount(), 0u) << "Querying requirements must not allocate a heap.";
}

TEST_F(VulkanTransientResourceAllocatorTest, RejectsPlacementsOutsideTheHeapOrMisaligned)
{
    const resource::TextureCreateDesc desc = makeDesc("Rejected");
    const allocator::TransientAllocationRequirements requirements = m_allocator->getTextureRequirements(desc);
    ASSERT_GT(requirements.size, 0u);

    const gp::UInt32 errorsBefore = m_vulkanErrors.m_errorCount;
    EXPECT_FALSE(m_allocator->createTexture(desc, 0u, m_allocator->getHeapSize()).isValid());
    if (requirements.alignment > 1u)
    {
        EXPECT_FALSE(m_allocator->createTexture(desc, 0u, 1u).isValid());
    }
    EXPECT_GT(m_vulkanErrors.m_errorCount, errorsBefore) << "Each rejection is logged.";
}

TEST_F(VulkanTransientResourceAllocatorTest, AliasedTexturesShareBytesAndHandOverThroughAliasingBarriers)
{
    command::CommandListImmediate& cmdList = command::getImmediateCommandList();
    const resource::TextureRef first = m_allocator->createTexture(makeDesc("TransientFirst"), 0u, 0u);
    const resource::TextureRef second = m_allocator->createTexture(makeDesc("TransientSecond"), 0u, 0u);
    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());
    EXPECT_EQ(m_allocator->getHeapCount(), 1u);
    EXPECT_NE(first->getNativeResource(), second->getNativeResource());
    EXPECT_TRUE(
        (first->getDesc().flags & resource::TextureCreateFlags::Transient) != resource::TextureCreateFlags::None
    );

    const view::UnorderedAccessViewRef firstUAV = cmdList.createUnorderedAccessView(
        first.get(), view::ViewDesc::createTextureUAV().setDimensionFromTexture(first.get()).asViewDesc()
    );
    const view::UnorderedAccessViewRef secondUAV = cmdList.createUnorderedAccessView(
        second.get(), view::ViewDesc::createTextureUAV().setDimensionFromTexture(second.get()).asViewDesc()
    );
    ASSERT_TRUE(firstUAV.isValid());
    ASSERT_TRUE(secondUAV.isValid());

    // First occupant: acquire, leave Discard (UNDEFINED layout), write red, then hand the bytes back.
    const sync::TransientAliasingInfo acquireFirst = sync::TransientAliasingInfo::acquire(first.get());
    recordTransition(
        sync::TransitionInfo(first.get(), sync::ResourceAccess::Discard, sync::ResourceAccess::UAVCompute),
        gp::ConstVectorView<sync::TransientAliasingInfo>(&acquireFirst, 1u)
    );
    cmdList.clearUAVFloat(firstUAV.get(), math::Vector4<gp::Float32>(1.0f, 0.0f, 0.0f, 1.0f));
    const sync::TransientAliasingInfo discardFirst = sync::TransientAliasingInfo::discard(first.get());
    recordTransition(
        sync::TransitionInfo(first.get(), sync::ResourceAccess::UAVCompute, sync::ResourceAccess::Discard),
        gp::ConstVectorView<sync::TransientAliasingInfo>(&discardFirst, 1u)
    );

    // Second occupant: its acquire waits on every write of the first, then it overwrites the same bytes with green.
    const sync::TransientAliasingOverlap overlap(first.get());
    const sync::TransientAliasingInfo acquireSecond = sync::TransientAliasingInfo::acquire(
        second.get(), gp::ConstVectorView<sync::TransientAliasingOverlap>(&overlap, 1u)
    );
    recordTransition(
        sync::TransitionInfo(second.get(), sync::ResourceAccess::Discard, sync::ResourceAccess::UAVCompute),
        gp::ConstVectorView<sync::TransientAliasingInfo>(&acquireSecond, 1u)
    );
    cmdList.clearUAVFloat(secondUAV.get(), math::Vector4<gp::Float32>(0.0f, 1.0f, 0.0f, 1.0f));
    // A plain transition also updates the tracked access that readSurfaceData() derives its source layout from.
    cmdList.transition(
        sync::TransitionInfo(second.get(), sync::ResourceAccess::UAVCompute, sync::ResourceAccess::CopySrc)
    );
    cmdList.immediateFlush(command::ImmediateFlushType::FlushRHIThread);

    gp::Vector<math::Color> pixels{};
    cmdList.readSurfaceData(second.get(), resource::IntRect({ 0, 0 }, { kExtent, kExtent }), pixels);
    ASSERT_EQ(pixels.size(), static_cast<gp::USize>(kExtent * kExtent));
    for (const math::Color& pixel: pixels)
    {
        EXPECT_EQ(pixel, math::Color(0u, 255u, 0u, 255u));
    }

    cmdList.blockUntilGPUIdle(true);
    EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
    EXPECT_EQ(validation::getValidationFailureCount(), 0u);
}

TEST_F(VulkanTransientResourceAllocatorTest, PlacesDeviceLocalBuffersBesideTexturesAndRejectsCpuWrittenOnes)
{
    const resource::BufferCreateDesc desc =
        resource::BufferCreateDesc::createStructured("TransientBuffer", 4096u, 16u)
            .addUsage(resource::BufferUsageFlags::Static | resource::BufferUsageFlags::UnorderedAccess);
    const allocator::TransientAllocationRequirements requirements = m_allocator->getBufferRequirements(desc);
    ASSERT_GE(requirements.size, 4096u);
    EXPECT_EQ(requirements.size % requirements.alignment, 0u) << "Whole granularity pages.";

    // Heaps are device-local: a CPU-written buffer must stay committed.
    resource::BufferCreateDesc dynamicDesc = desc;
    dynamicDesc.addUsage(resource::BufferUsageFlags::Dynamic);
    EXPECT_EQ(m_allocator->getBufferRequirements(dynamicDesc).size, 0u);
    EXPECT_FALSE(m_allocator->createBuffer(dynamicDesc, 0u, 0u).isValid());
    EXPECT_FALSE(m_allocator->createBuffer(desc, 0u, 1u).isValid()) << "Misaligned offset.";
    m_vulkanErrors.m_errorCount = 0u;   // The rejected placement logs an expected error.

    const resource::BufferRef first = m_allocator->createBuffer(desc, 0u, 0u);
    const resource::BufferRef second = m_allocator->createBuffer(desc, 0u, 0u);
    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());
    EXPECT_NE(
        static_cast<const VulkanBuffer*>(first.get())->getHandle(),
        static_cast<const VulkanBuffer*>(second.get())->getHandle()
    );
    EXPECT_NE(static_cast<const VulkanBuffer*>(first.get())->getHandle(), static_cast<VkBuffer>(VK_NULL_HANDLE));

    // A texture alive at the same time sits right after the buffer bytes in the same heap.
    const resource::TextureCreateDesc textureDesc = makeDesc("TransientNeighbor");
    const gp::UInt64 textureAlignment = m_allocator->getTextureRequirements(textureDesc).alignment;
    const gp::UInt64 textureOffset = (requirements.size + textureAlignment - 1u) / textureAlignment * textureAlignment;
    const resource::TextureRef neighbor = m_allocator->createTexture(textureDesc, 0u, textureOffset);
    ASSERT_TRUE(neighbor.isValid());
    EXPECT_EQ(m_allocator->getHeapCount(), 1u);

    command::CommandListImmediate& cmdList = command::getImmediateCommandList();
    const view::ViewDesc uavDesc = view::ViewDesc::createBufferUAV()
                                       .setType(view::BufferViewType::Structured)
                                       .setStride(16u)
                                       .setNumElements(256u)
                                       .asViewDesc();
    const view::UnorderedAccessViewRef firstUAV = cmdList.createUnorderedAccessView(first.get(), uavDesc);
    const view::UnorderedAccessViewRef secondUAV = cmdList.createUnorderedAccessView(second.get(), uavDesc);
    ASSERT_TRUE(firstUAV.isValid());
    ASSERT_TRUE(secondUAV.isValid());

    // Same hand-over as textures: acquire, write, discard; the next occupant's acquire names the first as overlap.
    const sync::TransientAliasingInfo acquireFirst = sync::TransientAliasingInfo::acquire(first.get());
    recordTransition(
        sync::TransitionInfo(first.get(), sync::ResourceAccess::Discard, sync::ResourceAccess::UAVCompute),
        gp::ConstVectorView<sync::TransientAliasingInfo>(&acquireFirst, 1u)
    );
    cmdList.clearUAVUint(firstUAV.get(), resource::UIntVector4(1u, 1u, 1u, 1u));
    const sync::TransientAliasingInfo discardFirst = sync::TransientAliasingInfo::discard(first.get());
    recordTransition(
        sync::TransitionInfo(first.get(), sync::ResourceAccess::UAVCompute, sync::ResourceAccess::Discard),
        gp::ConstVectorView<sync::TransientAliasingInfo>(&discardFirst, 1u)
    );
    const sync::TransientAliasingOverlap overlap(first.get());
    const sync::TransientAliasingInfo acquireSecond = sync::TransientAliasingInfo::acquire(
        second.get(), gp::ConstVectorView<sync::TransientAliasingOverlap>(&overlap, 1u)
    );
    recordTransition(
        sync::TransitionInfo(second.get(), sync::ResourceAccess::Discard, sync::ResourceAccess::UAVCompute),
        gp::ConstVectorView<sync::TransientAliasingInfo>(&acquireSecond, 1u)
    );
    cmdList.clearUAVUint(secondUAV.get(), resource::UIntVector4(2u, 2u, 2u, 2u));
    cmdList.immediateFlush(command::ImmediateFlushType::FlushRHIThread);
    cmdList.blockUntilGPUIdle();

    EXPECT_EQ(validation::getValidationFailureCount(), 0u) << validation::getLastValidationFailureMessage().data();
    EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::rhi::vulkan::tests
