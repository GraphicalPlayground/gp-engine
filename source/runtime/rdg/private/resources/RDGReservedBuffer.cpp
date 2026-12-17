// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/RDGReservedBuffer.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "device/RHIGlobals.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "sync/TransitionDesc.hpp"
#include "transfer/RDGCopyPasses.hpp"

namespace gp::rdg
{

namespace
{

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGReservedBuffers(
    "r.RDG.ReservedBuffers",
    1,
    "1: back RDGReservedBuffer owners and the geometry pools with sparse pages when the RHI supports reserved " "resources; 0: ordinary buffers (RDGReservedBuffer grows by copy). Read when a buffer is created.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

/// @brief Rounds `bytes` up to the sparse tile size, capped at `maxSize`.
[[nodiscard]] UInt32 alignToTile(const UInt32 bytes, const UInt32 maxSize) noexcept
{
    const UInt64 tile = rhi::getRHIGlobals().reservedResources.tileSizeInBytes;
    const UInt64 aligned = ((static_cast<UInt64>(bytes) + tile - 1u) / tile) * tile;
    return static_cast<UInt32>((aligned < maxSize) ? aligned : maxSize);
}

}   // namespace

bool isReservedBufferSupported() noexcept
{
    return rhi::getRHIGlobals().reservedResources.supported && g_cvarRDGReservedBuffers.getValueOnAnyThread() != 0;
}

bool commitReservedBufferImmediate(
    rhi::resource::Buffer& buffer,
    const rhi::sync::ResourceAccess restAccess,
    const UInt64 requiredBytes,
    UInt64& inOutCommittedBytes
) noexcept
{
    const UInt64 tile = rhi::getRHIGlobals().reservedResources.tileSizeInBytes;
    if (requiredBytes <= inOutCommittedBytes || tile == 0u)
    {
        return false;
    }
    const UInt64 size = buffer.getSize();
    const UInt64 aligned = ((requiredBytes + tile - 1u) / tile) * tile;
    const UInt64 target = (aligned < size) ? aligned : size;
    if (target <= inOutCommittedBytes)
    {
        return false;
    }
    rhi::command::getImmediateCommandList().transition(
        rhi::sync::TransitionInfo(&buffer, restAccess, restAccess, rhi::sync::CommitResourceInfo(target))
    );
    inOutCommittedBytes = target;
    return true;
}

bool RDGReservedBuffer::initialize(
    const char* const name,
    const UInt32 stride,
    const rhi::resource::BufferUsageFlags usage,
    const UInt32 initialSize,
    const UInt32 maxSize
) noexcept
{
    release();
    m_isSparse = isReservedBufferSupported();
    const UInt32 size = m_isSparse ? maxSize : ((initialSize < maxSize) ? initialSize : maxSize);
    const rhi::resource::BufferUsageFlags createUsage =
        m_isSparse ? (usage | rhi::resource::BufferUsageFlags::ReservedResource) : usage;
    m_buffer = rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::create(name, size, stride, createUsage)
    );
    if (!m_buffer.isValid())
    {
        m_isSparse = false;
        return false;
    }
    m_name = name;
    m_usage = usage;
    m_stride = stride;
    m_maxSize = maxSize;
    m_committedSize = 0u;
    m_isNew = true;
    return true;
}

void RDGReservedBuffer::release() noexcept
{
    m_buffer.reset();
    m_retired.reset();
    m_committedSize = 0u;
    m_isSparse = false;
    m_isNew = false;
}

RDGBufferHandle RDGReservedBuffer::registerBuffer(
    RDGBuilder& builder, const UInt32 requiredBytes, const rhi::sync::ResourceAccess restAccess
) noexcept
{
    // The previous frame's grow copy has been recorded by now: its source can go (the RHI defers the GPU release).
    m_retired.reset();
    if (!m_buffer.isValid())
    {
        return RDGBufferHandle{};
    }
    const UInt32 required = (requiredBytes < m_maxSize) ? requiredBytes : m_maxSize;
    const rhi::sync::ResourceAccess initialAccess = m_isNew ? rhi::sync::ResourceAccess::Discard : restAccess;

    if (m_isSparse)
    {
        const RDGBufferHandle handle = builder.importExternalBuffer(m_name, m_buffer.get(), initialAccess, restAccess);
        // Grow at once; shrink only once use halves and never below one tile, since every decommit drains the queue.
        const UInt32 target = alignToTile(required, m_maxSize);
        const bool needsGrow = target > m_committedSize;
        const bool needsShrink = target > 0u && target < m_committedSize && required <= m_committedSize / 2u;
        if (needsGrow || needsShrink)
        {
            m_committedSize = target;
            builder.queueCommitReservedBuffer(handle, m_committedSize);
        }
        m_isNew = false;
        return handle;
    }

    const UInt32 currentSize = m_buffer->getSize();
    if (required <= currentSize)
    {
        m_isNew = false;
        return builder.importExternalBuffer(m_name, m_buffer.get(), initialAccess, restAccess);
    }

    const UInt32 doubled = (currentSize > m_maxSize / 2u) ? m_maxSize : currentSize * 2u;
    const UInt32 grownSize = (doubled > required) ? doubled : required;
    rhi::resource::BufferRef grown = rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::create(m_name, grownSize, m_stride, m_usage)
    );
    if (!grown.isValid())
    {
        // Keep the old buffer: the frame still gets it, just without the extra bytes.
        m_isNew = false;
        return builder.importExternalBuffer(m_name, m_buffer.get(), initialAccess, restAccess);
    }

    const RDGBufferHandle handle =
        builder.importExternalBuffer(m_name, grown.get(), rhi::sync::ResourceAccess::Discard, restAccess);
    if (!m_isNew)
    {
        // Declared before the caller's passes, so every read and write of this frame orders after the copy.
        const RDGBufferHandle source =
            builder.importExternalBuffer("RDGReservedBuffer.GrowSource", m_buffer.get(), restAccess, restAccess);
        static_cast<void>(addCopyBufferPass(builder, source, 0u, handle, 0u, currentSize));
    }
    m_retired = std::move(m_buffer);
    m_buffer = std::move(grown);
    m_isNew = false;
    return handle;
}

UInt32 RDGReservedBuffer::getCapacity() const noexcept
{
    return m_buffer.isValid() ? m_buffer->getSize() : 0u;
}

UInt32 RDGReservedBuffer::getCommittedSize() const noexcept
{
    if (!m_buffer.isValid())
    {
        return 0u;
    }
    return m_isSparse ? m_committedSize : m_buffer->getSize();
}

}   // namespace gp::rdg
