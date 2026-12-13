// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/GpuOverflowReporter.hpp"
#include "debug/GpuMessageDispatcher.hpp"
#include "logging/LogMacros.hpp"

namespace gp::renderer
{

namespace
{

constexpr GpuMessageId kOverflowIds[] = { GpuMessageId::ClusterDagNodeQueueOverflow,
                                          GpuMessageId::ClusterDagVisibleClusterOverflow,
                                          GpuMessageId::ClusterDagPageRingOverflow };

void handleOverflowMessage(const GpuMessage& message, void* const userData) noexcept
{
    static_cast<GpuOverflowReporter*>(userData)->report(message);
}

}   // namespace

bool GpuOverflowReporter::registerHandlers(GpuMessageDispatcher& dispatcher) noexcept
{
    bool isRegistered = true;
    for (const GpuMessageId id: kOverflowIds)
    {
        isRegistered = dispatcher.registerHandler(id, &handleOverflowMessage, this) && isRegistered;
    }
    return isRegistered;
}

gp::UInt32 GpuOverflowReporter::getReportCount(const GpuMessageId id) const noexcept
{
    const gp::UInt32 index = static_cast<gp::UInt32>(id);
    return (index < kGpuMessageIdCount) ? m_reportCounts[index] : 0u;
}

gp::UInt32 GpuOverflowReporter::getLoggedCount() const noexcept
{
    return m_loggedCount;
}

void GpuOverflowReporter::report(const GpuMessage& message) noexcept
{
    if (message.id >= kGpuMessageIdCount || m_reportCounts[message.id]++ != 0u)
    {
        return;
    }
    ++m_loggedCount;
    switch (static_cast<GpuMessageId>(message.id))
    {
    case GpuMessageId::ClusterDagNodeQueueOverflow:
        GP_LOG_WARNING(
            LogRenderer,
            "Cluster DAG node queue overflow: {} of {} appends stored; overflowing subtrees fall back to their root " "cluster. Raise the queue capacity.",
            message.payload[1],
            message.payload[0]
        );
        break;
    case GpuMessageId::ClusterDagVisibleClusterOverflow:
        GP_LOG_WARNING(
            LogRenderer,
            "Cluster DAG visible cluster list full ({} entries); further clusters are dropped this frame.",
            message.payload[0]
        );
        break;
    case GpuMessageId::ClusterDagPageRingOverflow:
        GP_LOG_WARNING(
            LogRenderer,
            "Cluster DAG page feedback ring full ({} requests lost); streaming falls behind.",
            message.payload[0]
        );
        break;
    default:
        break;
    }
}

}   // namespace gp::renderer
