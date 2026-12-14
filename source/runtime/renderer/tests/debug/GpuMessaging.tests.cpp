// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/GpuMessaging.hpp"
#include "../../../rdg/tests/support/RDGDeviceTestFixture.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::renderer::tests
{

namespace
{

using rdg::RDGBufferHandle;

/// @brief Records every message a handler receives.
struct ReceivedMessages
{
    gp::Vector<GpuMessage> messages{};
};

void recordMessage(const GpuMessage& message, void* const userData) noexcept
{
    static_cast<ReceivedMessages*>(userData)->messages.pushBack(message);
}

/// @brief Base fixture of both backends: owns the messaging ring and steps graph frames.
template <typename InDeviceTest>
class GpuMessagingTestBase : public InDeviceTest
{
protected:
    GpuMessaging m_messaging{};

    virtual void TearDown() override
    {
        m_messaging.release();
        InDeviceTest::TearDown();
    }

    /// @brief Closes the open frame and opens `frameIndex`.
    void stepToFrame(const gp::UInt64 frameIndex) noexcept
    {
        this->endFrame();
        this->beginFrame(frameIndex);
    }
};

using GpuMessagingNullTest = GpuMessagingTestBase<rdg::tests::RDGNullDeviceTest>;
using GpuMessagingVulkanTest = GpuMessagingTestBase<rdg::tests::RDGVulkanDeviceTest>;

}   // namespace

TEST_F(GpuMessagingNullTest, BeginFrameCreatesAndClearsTheMessageBuffer)
{
    const gp::UInt32 passCount = m_builder.getPassCount();

    const RDGBufferHandle messages = m_messaging.beginFrame(m_builder);

    const rdg::RDGBufferNode* const node = m_builder.getBufferNode(messages);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("GpuMessages"));
    EXPECT_EQ(node->desc.size, kGpuMessageBufferBytes);
    EXPECT_EQ(node->desc.stride, static_cast<gp::UInt32>(sizeof(gp::UInt32)));
    ASSERT_EQ(m_builder.getPassCount(), passCount + 1u);
}

TEST_F(GpuMessagingNullTest, EndFrameQueuesOneReadbackCopy)
{
    const RDGBufferHandle messages = m_messaging.beginFrame(m_builder);
    const gp::UInt32 passCount = m_builder.getPassCount();

    EXPECT_TRUE(m_messaging.endFrame(m_builder, messages));

    EXPECT_EQ(m_builder.getPassCount(), passCount + 1u);
    EXPECT_FALSE(m_messaging.endFrame(m_builder, RDGBufferHandle{}));
}

TEST_F(GpuMessagingNullTest, ProcessCompletedFramesIsANoOpWithNothingPending)
{
    const GpuMessageDispatchStats beforeAnyFrame = m_messaging.processCompletedFrames(100u);
    EXPECT_EQ(beforeAnyFrame.delivered, 0u);
    EXPECT_EQ(beforeAnyFrame.unhandled, 0u);
    EXPECT_EQ(beforeAnyFrame.dropped, 0u);

    ASSERT_TRUE(m_messaging.endFrame(m_builder, m_messaging.beginFrame(m_builder)));
    m_messaging.release();

    const GpuMessageDispatchStats afterRelease = m_messaging.processCompletedFrames(100u);
    EXPECT_EQ(afterRelease.delivered + afterRelease.unhandled + afterRelease.dropped, 0u);
}

TEST_F(GpuMessagingNullTest, GetDispatcherReturnsTheRingsDispatcher)
{
    ReceivedMessages received{};

    ASSERT_TRUE(
        m_messaging.getDispatcher().registerHandler(GpuMessageId::ClusterDagPageRingOverflow, &recordMessage, &received)
    );

    EXPECT_TRUE(m_messaging.getDispatcher().hasHandler(GpuMessageId::ClusterDagPageRingOverflow));
}

TEST_F(GpuMessagingVulkanTest, MessagesOfFrameNReachTheirHandlerAtFrameNPlusLatency)
{
    constexpr gp::UInt64 kLatency = rdg::RDGReadbackBufferRing::kReadLatencyFrames;
    ReceivedMessages received{};
    ASSERT_TRUE(m_messaging.getDispatcher().registerHandler(
        GpuMessageId::ClusterDagVisibleClusterOverflow, &recordMessage, &received
    ));

    for (gp::UInt64 frame = 0u; frame <= kLatency; ++frame)
    {
        if (frame > 0u)
        {
            stepToFrame(frame);
        }
        const GpuMessageDispatchStats stats = m_messaging.processCompletedFrames(frame);
        EXPECT_EQ(stats.delivered, (frame == kLatency) ? 1u : 0u) << "frame " << frame;

        const RDGBufferHandle messages = m_messaging.beginFrame(m_builder);
        if (frame == 0u)
        {
            // Clearing every word to 1 stores one message: writeTotal 1, id 1, payload { 1, 1, 1 }.
            static_cast<void>(rdg::addClearUavPass(m_builder, messages, 1u));
        }
        ASSERT_TRUE(m_messaging.endFrame(m_builder, messages));
        ASSERT_TRUE(executeGraph()) << "frame " << frame;
    }

    ASSERT_EQ(received.messages.size(), 1u);
    EXPECT_EQ(received.messages[0].id, static_cast<gp::UInt32>(GpuMessageId::ClusterDagVisibleClusterOverflow));
    EXPECT_EQ(received.messages[0].payload[0], 1u);
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::renderer::tests
