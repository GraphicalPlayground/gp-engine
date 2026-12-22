// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGStagingReadback.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/GPUMask.hpp"
#include "device/DynamicRHI.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Pass data of a staging copy.
struct StagingReadbackPassData
{
    RDGBufferHandle source{};
    rhi::resource::StagingBuffer* stagingBuffer{ nullptr };
    rhi::sync::GPUFence* fence{ nullptr };
    gp::UInt32 sourceOffset{ 0u };
    gp::UInt32 numBytes{ 0u };
};

}   // namespace

bool RDGStagingReadback::initialize(const gp::Name name) noexcept
{
    release();
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi == nullptr)
    {
        return false;
    }
    m_stagingBuffer = rhi->createStagingBuffer();
    m_fence = rhi->createGPUFence(name);
    m_name = name;
    if (!isValid())
    {
        release();
        return false;
    }
    return true;
}

void RDGStagingReadback::release() noexcept
{
    m_stagingBuffer.reset();
    m_fence.reset();
    m_name = gp::Name{};
}

bool RDGStagingReadback::isValid() const noexcept
{
    return m_stagingBuffer.isValid() && m_fence.isValid();
}

RDGPassHandle RDGStagingReadback::enqueue(
    RDGBuilder& builder, const RDGBufferHandle source, const gp::UInt64 sourceOffset, const gp::UInt32 numBytes
) noexcept
{
    const RDGBufferNode* const sourceNode = builder.getBufferNode(source);
    if (!isValid() || sourceNode == nullptr || numBytes == 0u || sourceOffset > sourceNode->desc.size ||
        numBytes > sourceNode->desc.size - sourceOffset)
    {
        return RDGPassHandle::invalid();
    }

    m_fence->clear();
    return builder.addPass<StagingReadbackPassData>(
        m_name,
        RDGPassFlags::Copy | RDGPassFlags::Readback,
        [this, source, sourceOffset, numBytes](RDGPassBuilder& passBuilder, StagingReadbackPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readBuffer(source, rhi::sync::ResourceAccess::CopySrc));
        passData.source = source;
        passData.stagingBuffer = m_stagingBuffer.get();
        passData.fence = m_fence.get();
        passData.sourceOffset = static_cast<gp::UInt32>(sourceOffset);
        passData.numBytes = numBytes;
    },
        [](const RDGPassExecutionContext& ctx, const StagingReadbackPassData& passData) -> void
    {
        ctx.cmdList.copyToStagingBuffer(
            ctx.resources.getBuffer(passData.source), passData.stagingBuffer, passData.sourceOffset, passData.numBytes
        );
        ctx.cmdList.writeGPUFence(passData.fence);
    }
    );
}

bool RDGStagingReadback::read(const gp::VectorView<gp::UInt8> outBytes) noexcept
{
    if (!isValid() || outBytes.isEmpty())
    {
        return false;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    if (!m_fence->poll())
    {
        // Only callers reading sooner than the frame pacing allows get here. The fence must be submitted before it is
        // waited on, and the wait pumps the queues from this thread, so the RHI thread has to be idle.
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThread);
        m_fence->wait(cmdList, rhi::GPUMask::gpu0());
        if (!m_fence->poll())
        {
            return false;
        }
    }

    const gp::UInt32 numBytes = static_cast<gp::UInt32>(outBytes.size());
    const void* const mapped = cmdList.lockStagingBuffer(m_stagingBuffer.get(), m_fence.get(), 0u, numBytes);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(outBytes.data(), mapped, numBytes);
    cmdList.unlockStagingBuffer(m_stagingBuffer.get());
    return true;
}

}   // namespace gp::rdg
