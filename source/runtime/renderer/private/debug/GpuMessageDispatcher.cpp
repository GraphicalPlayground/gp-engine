// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/GpuMessageDispatcher.hpp"
#include "maths/base/Arithmetic.hpp"

namespace gp::renderer
{

bool GpuMessageDispatcher::registerHandler(
    const GpuMessageId id, const GpuMessageHandlerFn handler, void* const userData
) noexcept
{
    const gp::UInt32 index = static_cast<gp::UInt32>(id);
    if (index >= kGpuMessageIdCount || handler == nullptr || m_handlers[index].function != nullptr)
    {
        return false;
    }
    m_handlers[index] = Handler{ handler, userData };
    return true;
}

void GpuMessageDispatcher::unregisterHandler(const GpuMessageId id) noexcept
{
    const gp::UInt32 index = static_cast<gp::UInt32>(id);
    if (index < kGpuMessageIdCount)
    {
        m_handlers[index] = Handler{};
    }
}

bool GpuMessageDispatcher::hasHandler(const GpuMessageId id) const noexcept
{
    const gp::UInt32 index = static_cast<gp::UInt32>(id);
    return index < kGpuMessageIdCount && m_handlers[index].function != nullptr;
}

GpuMessageDispatchStats GpuMessageDispatcher::dispatch(const gp::ConstVectorView<gp::UInt32> words) const noexcept
{
    GpuMessageDispatchStats stats{};
    if (words.size() < kGpuMessageHeaderWords)
    {
        return stats;
    }
    const gp::UInt32 writeTotal = words[kGpuMessageWriteTotalWord];
    const gp::UInt32 present = static_cast<gp::UInt32>((words.size() - kGpuMessageHeaderWords) / kGpuMessageWords);
    const gp::UInt32 stored = gp::math::min(writeTotal, gp::math::min(kGpuMessageCapacity, present));
    stats.dropped = writeTotal - stored;

    for (gp::UInt32 i = 0u; i < stored; ++i)
    {
        const gp::UInt32 base = kGpuMessageHeaderWords + i * kGpuMessageWords;
        const GpuMessage message{
            words[base], { words[base + 1u], words[base + 2u], words[base + 3u] }
        };
        const Handler* const handler = (message.id < kGpuMessageIdCount) ? &m_handlers[message.id] : nullptr;
        if (handler == nullptr || handler->function == nullptr)
        {
            ++stats.unhandled;
            continue;
        }
        handler->function(message, handler->userData);
        ++stats.delivered;
    }
    return stats;
}

}   // namespace gp::renderer
