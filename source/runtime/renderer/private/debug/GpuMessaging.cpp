// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/GpuMessaging.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::renderer
{

gp::rdg::RDGBufferHandle GpuMessaging::beginFrame(gp::rdg::RDGBuilder& builder) noexcept
{
    const gp::rdg::RDGBufferHandle messages = builder.createBuffer(
        "GpuMessages",
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuMessages",
            kGpuMessageBufferBytes,
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::StructuredBuffer | gp::rhi::resource::BufferUsageFlags::UnorderedAccess
        )
    );
    static_cast<void>(gp::rdg::addClearUavPass(builder, messages, 0u));
    return messages;
}

bool GpuMessaging::endFrame(gp::rdg::RDGBuilder& builder, const gp::rdg::RDGBufferHandle messages) noexcept
{
    if (!messages.isValid())
    {
        return false;
    }
    if (!m_readback.isValid() &&
        !m_readback.initialize(
            gp::rhi::command::getImmediateCommandList(), "GpuMessagesReadback", kGpuMessageBufferBytes
        ))
    {
        return false;
    }
    return m_readback.enqueue(builder, messages).isValid();
}

GpuMessageDispatchStats GpuMessaging::processCompletedFrames(const gp::UInt64 currentFrameIndex) noexcept
{
    GpuMessageDispatchStats total{};
    const gp::VectorView<gp::UInt8> bytes(reinterpret_cast<gp::UInt8*>(m_words), sizeof(m_words));
    while (m_readback.isValid() && m_readback.tryRead(currentFrameIndex, bytes))
    {
        const GpuMessageDispatchStats frame =
            m_dispatcher.dispatch(gp::ConstVectorView<gp::UInt32>(m_words, kGpuMessageBufferWords));
        total.delivered += frame.delivered;
        total.unhandled += frame.unhandled;
        total.dropped += frame.dropped;
    }
    return total;
}

GpuMessageDispatcher& GpuMessaging::getDispatcher() noexcept
{
    return m_dispatcher;
}

void GpuMessaging::release() noexcept
{
    m_readback.release();
}

}   // namespace gp::renderer
