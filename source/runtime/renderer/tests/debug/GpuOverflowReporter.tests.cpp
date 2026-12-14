// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/GpuOverflowReporter.hpp"
#include "debug/GpuMessageDispatcher.hpp"
#include "logging/ILogSink.hpp"
#include "logging/Logger.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Counts the renderer's warnings while attached.
class RendererWarningSink final : public gp::log::ILogSink
{
public:
    RendererWarningSink() noexcept
        : ILogSink(gp::log::LogLevel::Warning)
    {
        m_isAttached = gp::log::Logger::instance().addSink(this) == gp::log::LogResult::Success;
    }

    virtual ~RendererWarningSink() noexcept override
    {
        if (m_isAttached)
        {
            static_cast<void>(gp::log::Logger::instance().removeSink(this));
        }
    }

    virtual void write(const gp::log::LogRecordView& record) noexcept override
    {
        if (record.categoryName == "LogRenderer")
        {
            ++m_warningCount;
        }
    }

    virtual void flush() noexcept override
    {}

    bool m_isAttached{ false };
    gp::UInt32 m_warningCount{ 0u };
};

[[nodiscard]] GpuMessage makeMessage(const GpuMessageId id, const gp::UInt32 value)
{
    return GpuMessage{
        static_cast<gp::UInt32>(id), { value, 0u, 0u }
    };
}

}   // namespace

TEST(GpuOverflowReporterTest, RegisterHandlersClaimsEveryOverflowId)
{
    GpuMessageDispatcher dispatcher{};
    GpuOverflowReporter reporter{};

    EXPECT_TRUE(reporter.registerHandlers(dispatcher));

    EXPECT_TRUE(dispatcher.hasHandler(GpuMessageId::ClusterDagNodeQueueOverflow));
    EXPECT_TRUE(dispatcher.hasHandler(GpuMessageId::ClusterDagVisibleClusterOverflow));
    EXPECT_TRUE(dispatcher.hasHandler(GpuMessageId::ClusterDagPageRingOverflow));
    // A second reporter finds every slot taken.
    GpuOverflowReporter other{};
    EXPECT_FALSE(other.registerHandlers(dispatcher));
}

TEST(GpuOverflowReporterTest, ReportLogsEachKindOnceAndCountsEveryReport)
{
    RendererWarningSink sink{};
    ASSERT_TRUE(sink.m_isAttached);
    GpuOverflowReporter reporter{};

    reporter.report(makeMessage(GpuMessageId::ClusterDagNodeQueueOverflow, 10u));
    reporter.report(makeMessage(GpuMessageId::ClusterDagNodeQueueOverflow, 11u));
    reporter.report(makeMessage(GpuMessageId::ClusterDagNodeQueueOverflow, 12u));
    reporter.report(makeMessage(GpuMessageId::ClusterDagPageRingOverflow, 1u));

    gp::log::Logger::instance().flush();

    EXPECT_EQ(reporter.getReportCount(GpuMessageId::ClusterDagNodeQueueOverflow), 3u);
    EXPECT_EQ(reporter.getReportCount(GpuMessageId::ClusterDagPageRingOverflow), 1u);
    EXPECT_EQ(reporter.getReportCount(GpuMessageId::ClusterDagVisibleClusterOverflow), 0u);
    EXPECT_EQ(reporter.getLoggedCount(), 2u);
    EXPECT_EQ(sink.m_warningCount, 2u);
}

TEST(GpuOverflowReporterTest, ReportIgnoresUnknownIds)
{
    GpuOverflowReporter reporter{};

    reporter.report(
        GpuMessage{
          1000u, { 0u, 0u, 0u }
    }
    );

    EXPECT_EQ(reporter.getLoggedCount(), 0u);
    EXPECT_EQ(reporter.getReportCount(GpuMessageId::Count), 0u);
}

TEST(GpuOverflowReporterTest, DispatchedOverflowReachesTheReporter)
{
    GpuMessageDispatcher dispatcher{};
    GpuOverflowReporter reporter{};
    ASSERT_TRUE(reporter.registerHandlers(dispatcher));
    gp::UInt32 words[kGpuMessageHeaderWords + kGpuMessageWords]{};
    words[kGpuMessageWriteTotalWord] = 1u;
    words[kGpuMessageHeaderWords] = static_cast<gp::UInt32>(GpuMessageId::ClusterDagVisibleClusterOverflow);
    words[kGpuMessageHeaderWords + 1u] = 64u;

    const GpuMessageDispatchStats stats =
        dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(words, kGpuMessageHeaderWords + kGpuMessageWords));

    EXPECT_EQ(stats.delivered, 1u);
    EXPECT_EQ(reporter.getReportCount(GpuMessageId::ClusterDagVisibleClusterOverflow), 1u);
    EXPECT_EQ(reporter.getLoggedCount(), 1u);
}

}   // namespace gp::renderer::tests
