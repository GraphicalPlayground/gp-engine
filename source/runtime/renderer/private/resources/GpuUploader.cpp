// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuUploader.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "sync/TransitionDesc.hpp"
#include "texture/TextureLayout.hpp"
#include <utility>

namespace gp::renderer
{

namespace
{

constexpr UInt64 kDefaultStagingSlotBytes = 16ull * 1024ull * 1024ull;
constexpr UInt64 kStagingAlignmentBytes = 16ull;

gp::console::AutoConsoleVariable<gp::Float32>
    g_cvarUploadBudgetMB("r.Upload.BudgetMB", 16.0f, "Per-frame GPU upload staging budget in MiB.");

[[nodiscard]] constexpr UInt64 alignUp(const UInt64 value, const UInt64 alignment) noexcept
{
    return (value + alignment - 1ull) & ~(alignment - 1ull);
}

[[nodiscard]] rhi::resource::BufferRef createStagingRingBuffer(const UInt32 slotIndex, const UInt64 capacity) noexcept
{
    const char* const kNames[3] = { "GpuUploader.Staging0", "GpuUploader.Staging1", "GpuUploader.Staging2" };
    const char* const name = (slotIndex < 3u) ? kNames[slotIndex] : "GpuUploader.Staging";
    constexpr rhi::resource::BufferUsageFlags kUsage = rhi::resource::BufferUsageFlags::Dynamic |
                                                       rhi::resource::BufferUsageFlags::SourceCopy |
                                                       rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    return rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::create(name, static_cast<UInt32>(capacity), 1u, kUsage)
            .setInitialState(rhi::sync::ResourceAccess::CopySrc)
    );
}

}   // namespace

GpuUploader::GpuUploader(const GpuUploaderDesc& desc) noexcept
    : m_resources(desc.resources)
    , m_budgetBytesOverride(desc.budgetBytesOverride)
{
    const UInt64 initialSlotCapacity =
        (desc.stagingCapacityPerFrameBytes > 0u)
            ? desc.stagingCapacityPerFrameBytes
            : (desc.budgetBytesOverride > 0u ? desc.budgetBytesOverride : kDefaultStagingSlotBytes);
    for (UInt32 i = 0u; i < rdg::kMaxFramesInFlight; ++i)
    {
        m_ring[i].buffer = createStagingRingBuffer(i, initialSlotCapacity);
        if (m_ring[i].buffer.isValid())
        {
            m_ring[i].capacity = initialSlotCapacity;
        }
        m_ring[i].writeCursor = 0u;
    }
}

GpuUploader::~GpuUploader() noexcept = default;

UploadTicket GpuUploader::enqueueBuffer(
    rhi::resource::Buffer* const dstBuffer,
    const UInt64 dstOffset,
    const gp::ConstVectorView<UInt8> bytes,
    const rhi::sync::ResourceAccess dstStateBefore,
    const rhi::sync::ResourceAccess dstStateAfter,
    const UploadCompleteFn onComplete,
    void* const userData
) noexcept
{
    if (dstBuffer == nullptr || bytes.isEmpty())
    {
        return kInvalidUploadTicket;
    }

    const UploadTicket ticket = m_nextTicket++;
    PendingUpload item{};
    item.ticket = ticket;
    item.kind = UploadKind::Buffer;
    item.dstBuffer = dstBuffer;
    item.dstOffset = dstOffset;
    item.dstStateBefore = dstStateBefore;
    item.dstStateAfter = dstStateAfter;
    item.bytes.resizeUninitialized(bytes.size());
    gp::memory::copyMemory(item.bytes.data(), bytes.data(), bytes.size());

    TicketState state{};
    state.remainingSubUploads = 1u;
    state.ready = false;
    state.onComplete = onComplete;
    state.userData = userData;

    m_tickets.insert(ticket, state);
    m_pendingUploads.pushBack(std::move(item));
    return ticket;
}

UploadTicket GpuUploader::enqueueBufferBatch(
    const gp::ConstVectorView<BufferUploadSlice> slices, const UploadCompleteFn onComplete, void* const userData
) noexcept
{
    UInt32 validSliceCount = 0u;
    for (USize i = 0u; i < slices.size(); ++i)
    {
        if (slices[i].dstBuffer != nullptr && !slices[i].bytes.isEmpty())
        {
            ++validSliceCount;
        }
    }

    if (validSliceCount == 0u)
    {
        return kInvalidUploadTicket;
    }

    const UploadTicket ticket = m_nextTicket++;
    TicketState state{};
    state.remainingSubUploads = validSliceCount;
    state.ready = false;
    state.onComplete = onComplete;
    state.userData = userData;
    m_tickets.insert(ticket, state);

    for (USize i = 0u; i < slices.size(); ++i)
    {
        const BufferUploadSlice& slice = slices[i];
        if (slice.dstBuffer == nullptr || slice.bytes.isEmpty())
        {
            continue;
        }

        PendingUpload item{};
        item.ticket = ticket;
        item.kind = UploadKind::Buffer;
        item.dstBuffer = slice.dstBuffer;
        item.dstOffset = slice.dstOffset;
        item.dstStateBefore = slice.dstStateBefore;
        item.dstStateAfter = slice.dstStateAfter;
        item.bytes.resizeUninitialized(slice.bytes.size());
        gp::memory::copyMemory(item.bytes.data(), slice.bytes.data(), slice.bytes.size());
        m_pendingUploads.pushBack(std::move(item));
    }

    return ticket;
}

UploadTicket GpuUploader::enqueueTextureMip(
    const TextureHandle textureHandle,
    const UInt32 mipIndex,
    const gp::ConstVectorView<UInt8> bytes,
    const UploadCompleteFn onComplete,
    void* const userData
) noexcept
{
    if (m_resources == nullptr || bytes.isEmpty())
    {
        return kInvalidUploadTicket;
    }

    const GpuTexture* const texRecord = m_resources->getTextureRecord(textureHandle);
    if (texRecord == nullptr || mipIndex >= texRecord->layout.mipCount ||
        bytes.size() != rendercore::computeMipByteSize(texRecord->layout, mipIndex))
    {
        return kInvalidUploadTicket;
    }

    const UploadTicket ticket = m_nextTicket++;
    PendingUpload item{};
    item.ticket = ticket;
    item.kind = UploadKind::TextureMip;
    item.textureHandle = textureHandle;
    item.mipIndex = mipIndex;
    item.bytes.resizeUninitialized(bytes.size());
    gp::memory::copyMemory(item.bytes.data(), bytes.data(), bytes.size());

    TicketState state{};
    state.remainingSubUploads = 1u;
    state.ready = false;
    state.onComplete = onComplete;
    state.userData = userData;

    m_tickets.insert(ticket, state);
    m_pendingUploads.pushBack(std::move(item));
    return ticket;
}

UploadTicket GpuUploader::enqueueTextureMips(
    const TextureHandle textureHandle,
    const TextureUploadDesc& desc,
    const UploadCompleteFn onComplete,
    void* const userData
) noexcept
{
    if (m_resources == nullptr)
    {
        return kInvalidUploadTicket;
    }

    const GpuTexture* const texRecord = m_resources->getTextureRecord(textureHandle);
    if (texRecord == nullptr || desc.mips.size() != texRecord->layout.mipCount)
    {
        return kInvalidUploadTicket;
    }

    UInt32 validMipCount = 0u;
    for (UInt32 mip = 0u; mip < texRecord->layout.mipCount; ++mip)
    {
        const USize size = desc.mips[mip].size();
        if (size == 0u)
        {
            continue;
        }
        if (size != rendercore::computeMipByteSize(texRecord->layout, mip))
        {
            return kInvalidUploadTicket;
        }
        ++validMipCount;
    }

    if (validMipCount == 0u)
    {
        return kInvalidUploadTicket;
    }

    const UploadTicket ticket = m_nextTicket++;
    TicketState state{};
    state.remainingSubUploads = validMipCount;
    state.ready = false;
    state.onComplete = onComplete;
    state.userData = userData;
    m_tickets.insert(ticket, state);

    // Enqueue mip tail first (highest mipIndex down to mip 0) so coarse mips become resident first.
    for (UInt32 rev = 0u; rev < texRecord->layout.mipCount; ++rev)
    {
        const UInt32 mip = texRecord->layout.mipCount - 1u - rev;
        const gp::ConstVectorView<UInt8> mipBytes = desc.mips[mip];
        if (mipBytes.isEmpty())
        {
            continue;
        }

        PendingUpload item{};
        item.ticket = ticket;
        item.kind = UploadKind::TextureMip;
        item.textureHandle = textureHandle;
        item.mipIndex = mip;
        item.bytes.resizeUninitialized(mipBytes.size());
        gp::memory::copyMemory(item.bytes.data(), mipBytes.data(), mipBytes.size());
        m_pendingUploads.pushBack(std::move(item));
    }

    return ticket;
}

UInt64 GpuUploader::flushFrame() noexcept
{
    if (m_pendingUploads.isEmpty())
    {
        return 0u;
    }

    const UInt32 slotIndex = static_cast<UInt32>(m_frameIndex % rdg::kMaxFramesInFlight);
    const UInt64 budgetBytes = getEffectiveBudgetBytes();
    const UInt64 retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;

    UInt64 bytesUploaded = 0u;
    USize consumedCount = 0u;

    for (USize i = 0u; i < m_pendingUploads.size(); ++i)
    {
        const PendingUpload& item = m_pendingUploads[i];
        const UInt64 itemBytes = static_cast<UInt64>(item.bytes.size());

        // Stop if this item would exceed the frame budget, unless nothing has been uploaded yet (no starvation).
        if (bytesUploaded > 0u && (bytesUploaded + itemBytes) > budgetBytes)
        {
            break;
        }

        bool dispatched = false;
        if (item.kind == UploadKind::Buffer)
        {
            dispatched = dispatchBufferUpload(slotIndex, item);
        }
        else
        {
            dispatched = dispatchTextureMipUpload(item);
        }

        if (!dispatched)
        {
            break;
        }

        InFlightUpload inFlight{};
        inFlight.ticket = item.ticket;
        inFlight.kind = item.kind;
        inFlight.textureHandle = item.textureHandle;
        inFlight.mipIndex = item.mipIndex;
        inFlight.retireFrame = retireFrame;
        m_inFlightUploads.pushBack(inFlight);

        bytesUploaded += itemBytes;
        ++consumedCount;
    }

    if (consumedCount > 0u)
    {
        rhi::command::getImmediateCommandList().immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThread);

        if (consumedCount == m_pendingUploads.size())
        {
            m_pendingUploads.clear();
        }
        else
        {
            const USize remaining = m_pendingUploads.size() - consumedCount;
            for (USize i = 0u; i < remaining; ++i)
            {
                m_pendingUploads[i] = std::move(m_pendingUploads[i + consumedCount]);
            }
            m_pendingUploads.resize(remaining);
        }
    }

    return bytesUploaded;
}

UInt32 GpuUploader::advanceFrame() noexcept
{
    ++m_frameIndex;

    // Reset the staging slot that just became free for reuse on the new frame.
    const UInt32 freeSlotIndex = static_cast<UInt32>(m_frameIndex % rdg::kMaxFramesInFlight);
    m_ring[freeSlotIndex].writeCursor = 0u;

    UInt32 retiredTicketCount = 0u;
    USize retiredSubCount = 0u;

    // Retire in strict FIFO order (in-flight entries are monotonically ordered by retireFrame).
    for (USize i = 0u; i < m_inFlightUploads.size(); ++i)
    {
        const InFlightUpload& item = m_inFlightUploads[i];
        if (item.retireFrame > m_frameIndex)
        {
            break;
        }

        if (item.kind == UploadKind::TextureMip && m_resources != nullptr)
        {
            m_resources->setTextureMinResidentMip(item.textureHandle, item.mipIndex);
        }

        TicketState* const ticketState = m_tickets.findPtr(item.ticket);
        if (ticketState != nullptr && !ticketState->ready)
        {
            if (ticketState->remainingSubUploads > 0u)
            {
                --ticketState->remainingSubUploads;
            }
            if (ticketState->remainingSubUploads == 0u)
            {
                ticketState->ready = true;
                ++retiredTicketCount;
                if (ticketState->onComplete != nullptr)
                {
                    ticketState->onComplete(item.ticket, ticketState->userData);
                }
            }
        }

        ++retiredSubCount;
    }

    if (retiredSubCount > 0u)
    {
        if (retiredSubCount == m_inFlightUploads.size())
        {
            m_inFlightUploads.clear();
        }
        else
        {
            const USize remaining = m_inFlightUploads.size() - retiredSubCount;
            for (USize i = 0u; i < remaining; ++i)
            {
                m_inFlightUploads[i] = m_inFlightUploads[i + retiredSubCount];
            }
            m_inFlightUploads.resize(remaining);
        }
    }

    return retiredTicketCount;
}

bool GpuUploader::isReady(const UploadTicket ticket) const noexcept
{
    const TicketState* const state = m_tickets.findPtr(ticket);
    return (state != nullptr) && state->ready;
}

UInt32 GpuUploader::getPendingUploadCount() const noexcept
{
    return static_cast<UInt32>(m_pendingUploads.size());
}

UInt32 GpuUploader::getInFlightUploadCount() const noexcept
{
    return static_cast<UInt32>(m_inFlightUploads.size());
}

UInt64 GpuUploader::getEffectiveBudgetBytes() const noexcept
{
    if (m_budgetBytesOverride > 0u)
    {
        return m_budgetBytesOverride;
    }

    const Float32 budgetMB = g_cvarUploadBudgetMB.getValueOnRenderThread();
    if (budgetMB <= 0.0f)
    {
        return kDefaultStagingSlotBytes;
    }

    return static_cast<UInt64>(static_cast<Float64>(budgetMB) * 1024.0 * 1024.0);
}

void GpuUploader::setBudgetBytesOverride(const UInt64 budgetBytes) noexcept
{
    m_budgetBytesOverride = budgetBytes;
}

UInt64 GpuUploader::getFrameIndex() const noexcept
{
    return m_frameIndex;
}

bool GpuUploader::ensureStagingSlotCapacity(const UInt32 slotIndex, const UInt64 requiredBytes) noexcept
{
    StagingSlot& slot = m_ring[slotIndex];
    if (slot.buffer.isValid() && slot.capacity >= requiredBytes)
    {
        return true;
    }

    const UInt64 newCapacity = alignUp(requiredBytes, 4096ull);
    rhi::resource::BufferRef newBuffer = createStagingRingBuffer(slotIndex, newCapacity);
    if (!newBuffer.isValid())
    {
        return false;
    }

    slot.buffer = std::move(newBuffer);
    slot.capacity = newCapacity;
    slot.writeCursor = 0u;
    return true;
}

bool GpuUploader::dispatchBufferUpload(const UInt32 slotIndex, const PendingUpload& upload) noexcept
{
    const UInt64 byteSize = static_cast<UInt64>(upload.bytes.size());
    StagingSlot& slot = m_ring[slotIndex];
    const UInt64 alignedOffset = alignUp(slot.writeCursor, kStagingAlignmentBytes);
    const UInt64 requiredEnd = alignedOffset + byteSize;

    if (!ensureStagingSlotCapacity(slotIndex, requiredEnd))
    {
        return false;
    }

    const UInt64 writeOffset = (slot.writeCursor == 0u) ? 0u : alignedOffset;
    rhi::command::CommandListImmediate& cmd = rhi::command::getImmediateCommandList();

    // Triple-buffered staging ring writes strictly disjoint `[writeOffset, writeOffset + byteSize)` ranges per frame
    // and never touches in-flight frames; use `WriteOnlyNoOverwrite` so `lockBuffer` writes directly into the
    // persistent host mapping instead of renaming/reallocating the entire 16 MiB ring buffer on every slice.
    void* const mapped = cmd.lockBuffer(
        slot.buffer.get(),
        static_cast<UInt32>(writeOffset),
        static_cast<UInt32>(byteSize),
        rhi::resource::ResourceLockMode::WriteOnlyNoOverwrite
    );
    if (mapped == nullptr)
    {
        return false;
    }

    gp::memory::copyMemory(mapped, upload.bytes.data(), upload.bytes.size());
    cmd.unlockBuffer(slot.buffer.get());

    if (upload.dstStateBefore != rhi::sync::ResourceAccess::CopyDest)
    {
        cmd.transition(
            rhi::sync::TransitionInfo(upload.dstBuffer, upload.dstStateBefore, rhi::sync::ResourceAccess::CopyDest)
        );
    }

    cmd.copyBufferRegion(upload.dstBuffer, upload.dstOffset, slot.buffer.get(), writeOffset, byteSize);

    if (upload.dstStateAfter != rhi::sync::ResourceAccess::CopyDest)
    {
        cmd.transition(
            rhi::sync::TransitionInfo(upload.dstBuffer, rhi::sync::ResourceAccess::CopyDest, upload.dstStateAfter)
        );
    }

    slot.writeCursor = writeOffset + byteSize;
    return true;
}

bool GpuUploader::dispatchTextureMipUpload(const PendingUpload& upload) noexcept
{
    if (m_resources == nullptr)
    {
        return false;
    }

    const GpuTexture* const texRecord = m_resources->getTextureRecord(upload.textureHandle);
    if (texRecord == nullptr || !texRecord->texture.isValid())
    {
        return false;
    }

    const rendercore::TextureLayoutHeader& layout = texRecord->layout;
    const math::PixelFormatInfo& info = math::getPixelFormatInfo(layout.format);
    const UInt32 width = (layout.width >> upload.mipIndex) > 0u ? (layout.width >> upload.mipIndex) : 1u;
    const UInt32 height = (layout.height >> upload.mipIndex) > 0u ? (layout.height >> upload.mipIndex) : 1u;
    const UInt32 rowPitch = static_cast<UInt32>(info.getBlockCountForWidth(width) * info.blockBytes);

    rhi::command::getImmediateCommandList().updateTexture2D(
        texRecord->texture.get(),
        upload.mipIndex,
        rhi::resource::UpdateTextureRegion2D(0u, 0u, 0, 0, width, height),
        rowPitch,
        upload.bytes.data()
    );
    return true;
}

}   // namespace gp::renderer
