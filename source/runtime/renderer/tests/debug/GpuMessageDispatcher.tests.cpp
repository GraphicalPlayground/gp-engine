// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/GpuMessageDispatcher.hpp"
#include "containers/arrays/Vector.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Records every message a handler receives.
struct ReceivedMessages
{
    gp::Vector<GpuMessage> messages{};
};

void recordMessage(const GpuMessage& message, void* const userData) noexcept
{
    static_cast<ReceivedMessages*>(userData)->messages.pushBack(message);
}

/// @brief Builds a frame buffer holding `messages`, with `writeTotal` in the header.
[[nodiscard]] gp::Vector<gp::UInt32>
    makeFrameWords(const gp::UInt32 writeTotal, const gp::Vector<GpuMessage>& messages, const gp::UInt32 wordCount)
{
    gp::Vector<gp::UInt32> words{};
    words.resize(wordCount, 0u);
    words[kGpuMessageWriteTotalWord] = writeTotal;
    for (gp::UInt32 i = 0u; i < messages.size(); ++i)
    {
        const gp::UInt32 base = kGpuMessageHeaderWords + i * kGpuMessageWords;
        words[base] = messages[i].id;
        for (gp::UInt32 p = 0u; p < 3u; ++p)
        {
            words[base + 1u + p] = messages[i].payload[p];
        }
    }
    return words;
}

[[nodiscard]] GpuMessage makeMessage(const GpuMessageId id, const gp::UInt32 a, const gp::UInt32 b, const gp::UInt32 c)
{
    return GpuMessage{
        static_cast<gp::UInt32>(id), { a, b, c }
    };
}

}   // namespace

TEST(GpuMessageDispatcherTest, RegisterRejectsNullOutOfRangeAndDuplicateHandlers)
{
    GpuMessageDispatcher dispatcher{};
    ReceivedMessages received{};

    EXPECT_FALSE(dispatcher.hasHandler(GpuMessageId::ClusterDagNodeQueueOverflow));
    EXPECT_FALSE(dispatcher.registerHandler(GpuMessageId::ClusterDagNodeQueueOverflow, nullptr, &received));
    EXPECT_FALSE(dispatcher.registerHandler(GpuMessageId::Count, &recordMessage, &received));

    EXPECT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagNodeQueueOverflow, &recordMessage, &received));
    EXPECT_TRUE(dispatcher.hasHandler(GpuMessageId::ClusterDagNodeQueueOverflow));
    EXPECT_FALSE(dispatcher.registerHandler(GpuMessageId::ClusterDagNodeQueueOverflow, &recordMessage, &received));
    EXPECT_FALSE(dispatcher.hasHandler(GpuMessageId::ClusterDagPageRingOverflow));
    EXPECT_FALSE(dispatcher.hasHandler(GpuMessageId::Count));
}

TEST(GpuMessageDispatcherTest, UnregisterFreesTheSlot)
{
    GpuMessageDispatcher dispatcher{};
    ReceivedMessages received{};
    ASSERT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagPageRingOverflow, &recordMessage, &received));

    dispatcher.unregisterHandler(GpuMessageId::ClusterDagPageRingOverflow);
    dispatcher.unregisterHandler(GpuMessageId::Count);

    EXPECT_FALSE(dispatcher.hasHandler(GpuMessageId::ClusterDagPageRingOverflow));
    EXPECT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagPageRingOverflow, &recordMessage, &received));
}

TEST(GpuMessageDispatcherTest, DispatchDeliversStoredMessagesInOrder)
{
    GpuMessageDispatcher dispatcher{};
    ReceivedMessages queue{};
    ReceivedMessages ring{};
    ASSERT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagNodeQueueOverflow, &recordMessage, &queue));
    ASSERT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagPageRingOverflow, &recordMessage, &ring));
    gp::Vector<GpuMessage> sent{};
    sent.pushBack(makeMessage(GpuMessageId::ClusterDagNodeQueueOverflow, 10u, 8u, 0u));
    sent.pushBack(makeMessage(GpuMessageId::ClusterDagPageRingOverflow, 3u, 0u, 0u));
    sent.pushBack(makeMessage(GpuMessageId::ClusterDagNodeQueueOverflow, 20u, 8u, 0u));
    const gp::Vector<gp::UInt32> words = makeFrameWords(3u, sent, kGpuMessageBufferWords);

    const GpuMessageDispatchStats stats =
        dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(words.data(), words.size()));

    EXPECT_EQ(stats.delivered, 3u);
    EXPECT_EQ(stats.unhandled, 0u);
    EXPECT_EQ(stats.dropped, 0u);
    ASSERT_EQ(queue.messages.size(), 2u);
    EXPECT_EQ(queue.messages[0].payload[0], 10u);
    EXPECT_EQ(queue.messages[0].payload[1], 8u);
    EXPECT_EQ(queue.messages[1].payload[0], 20u);
    ASSERT_EQ(ring.messages.size(), 1u);
    EXPECT_EQ(ring.messages[0].id, static_cast<gp::UInt32>(GpuMessageId::ClusterDagPageRingOverflow));
    EXPECT_EQ(ring.messages[0].payload[0], 3u);
}

TEST(GpuMessageDispatcherTest, DispatchCountsUnknownAndUnhandledIds)
{
    GpuMessageDispatcher dispatcher{};
    gp::Vector<GpuMessage> sent{};
    sent.pushBack(makeMessage(GpuMessageId::ClusterDagVisibleClusterOverflow, 1u, 0u, 0u));
    sent.pushBack(
        GpuMessage{
          1000u, { 0u, 0u, 0u }
    }
    );
    const gp::Vector<gp::UInt32> words = makeFrameWords(2u, sent, kGpuMessageBufferWords);

    const GpuMessageDispatchStats stats =
        dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(words.data(), words.size()));

    EXPECT_EQ(stats.delivered, 0u);
    EXPECT_EQ(stats.unhandled, 2u);
    EXPECT_EQ(stats.dropped, 0u);
}

TEST(GpuMessageDispatcherTest, DispatchReportsSendsPastTheCapacityAsDropped)
{
    GpuMessageDispatcher dispatcher{};
    ReceivedMessages received{};
    ASSERT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagPageRingOverflow, &recordMessage, &received));
    gp::Vector<GpuMessage> sent{};
    for (gp::UInt32 i = 0u; i < kGpuMessageCapacity; ++i)
    {
        sent.pushBack(makeMessage(GpuMessageId::ClusterDagPageRingOverflow, i, 0u, 0u));
    }
    const gp::Vector<gp::UInt32> words = makeFrameWords(kGpuMessageCapacity + 5u, sent, kGpuMessageBufferWords);

    const GpuMessageDispatchStats stats =
        dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(words.data(), words.size()));

    EXPECT_EQ(stats.delivered, kGpuMessageCapacity);
    EXPECT_EQ(stats.dropped, 5u);
    ASSERT_EQ(received.messages.size(), kGpuMessageCapacity);
    EXPECT_EQ(received.messages[kGpuMessageCapacity - 1u].payload[0], kGpuMessageCapacity - 1u);
}

TEST(GpuMessageDispatcherTest, DispatchReadsOnlyTheWholeMessagesPresent)
{
    GpuMessageDispatcher dispatcher{};
    ReceivedMessages received{};
    ASSERT_TRUE(dispatcher.registerHandler(GpuMessageId::ClusterDagPageRingOverflow, &recordMessage, &received));
    gp::Vector<GpuMessage> sent{};
    sent.pushBack(makeMessage(GpuMessageId::ClusterDagPageRingOverflow, 1u, 0u, 0u));
    // Room for one message plus two stray words: the header claims three.
    const gp::Vector<gp::UInt32> words = makeFrameWords(3u, sent, kGpuMessageHeaderWords + kGpuMessageWords + 2u);

    const GpuMessageDispatchStats stats =
        dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(words.data(), words.size()));

    EXPECT_EQ(stats.delivered, 1u);
    EXPECT_EQ(stats.dropped, 2u);
    EXPECT_EQ(received.messages.size(), 1u);
}

TEST(GpuMessageDispatcherTest, DispatchOfATruncatedHeaderDoesNothing)
{
    GpuMessageDispatcher dispatcher{};
    const gp::UInt32 words[2] = { 5u, 0u };

    const GpuMessageDispatchStats stats = dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(words, 2u));

    EXPECT_EQ(stats.delivered, 0u);
    EXPECT_EQ(stats.unhandled, 0u);
    EXPECT_EQ(stats.dropped, 0u);
}

}   // namespace gp::renderer::tests
