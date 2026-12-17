// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "resources/Buffer.hpp"       // IWYU pragma: keep
#include "resources/BufferDesc.hpp"   // IWYU pragma: keep
#include "sync/SyncEnums.hpp"

namespace gp::rdg
{

/// @brief Returns whether `RDGReservedBuffer` backs new buffers with sparse pages.
/// @details True when the RHI reports `reservedResources.supported` and `r.RDG.ReservedBuffers` is non-zero.
/// @return True when reserved (sparse) buffers are available and enabled.
[[nodiscard]] GP_RDG_API bool isReservedBufferSupported() noexcept;

/// @brief Commits the pages of a reserved buffer up to `requiredBytes` on the immediate command list (grow-only).
/// @details For owners that write outside the graph (`lockBuffer`, `GpuUploader`): call it before writing a range. The
///          commit is a `restAccess -> restAccess` transition, so the RHI binds the pages on the queue before any later
///          command of the immediate list runs (`VulkanQueue::bindReservedResources`). Never decommits.
/// @param[in] buffer Buffer created with `BufferUsageFlags::ReservedResource`.
/// @param[in] restAccess State the buffer rests in outside the graph (its tracked state at this point).
/// @param[in] requiredBytes Bytes that must be backed; rounded up to the sparse tile and capped at the buffer size.
/// @param[in,out] inOutCommittedBytes Bytes already committed; raised when a commit is recorded.
/// @return True when a commit was recorded.
GP_RDG_API bool commitReservedBufferImmediate(
    rhi::resource::Buffer& buffer,
    rhi::sync::ResourceAccess restAccess,
    UInt64 requiredBytes,
    UInt64& inOutCommittedBytes
) noexcept;

/// @brief Persistent GPU buffer that grows without moving: sparse pages when available, grow-by-copy otherwise.
/// @details Sparse mode reserves the whole virtual range once (`BufferUsageFlags::ReservedResource`) and each
///          `registerBuffer()` queues an `RDGBuilder::queueCommitReservedBuffer()` for the bytes in use, so offsets and
///          bindless addresses never change and memory follows the high-water mark both ways. Fallback mode owns an
///          ordinary buffer; when a frame needs more, it allocates a larger one and adds a GPU copy of the old contents
///          ahead of every pass of that frame. Either way the caller sees one buffer whose first `getCapacity()` bytes
///          hold its data.
/// @note Not thread-safe. Shrinking in sparse mode waits until use halves (hysteresis): every decommit drains the
///       queue (`VulkanQueue::bindReservedResources`).
class GP_RDG_API RDGReservedBuffer final
{
public:
    /// @brief Creates an empty, uninitialized owner.
    RDGReservedBuffer() noexcept = default;

    /// @brief Releases the buffers.
    ~RDGReservedBuffer() noexcept = default;

    RDGReservedBuffer(const RDGReservedBuffer&) = delete;
    RDGReservedBuffer& operator=(const RDGReservedBuffer&) = delete;
    RDGReservedBuffer(RDGReservedBuffer&&) = delete;
    RDGReservedBuffer& operator=(RDGReservedBuffer&&) = delete;

    /// @brief Creates the backing buffer.
    /// @param[in] name Debug and RDG import name; must outlive the owner (a string literal).
    /// @param[in] stride Element stride in bytes.
    /// @param[in] usage Usage flags (`ReservedResource` is added in sparse mode).
    /// @param[in] initialSize Fallback-mode starting size in bytes (`> 0`).
    /// @param[in] maxSize Largest size ever needed; the sparse virtual reservation and the fallback growth ceiling.
    /// @return True if the buffer was created.
    [[nodiscard]] bool initialize(
        const char* name, UInt32 stride, rhi::resource::BufferUsageFlags usage, UInt32 initialSize, UInt32 maxSize
    ) noexcept;

    /// @brief Releases the buffers; the owner can be initialized again.
    void release() noexcept;

    /// @brief Imports the buffer into `builder`, making at least `requiredBytes` usable for this frame.
    /// @details Sparse: queues a 64 KiB-aligned commit when the need grows (or halves; the last tile stays). Fallback:
    /// grows by copy when
    ///          `requiredBytes > getCapacity()` (doubling, capped at `maxSize`), keeping the old buffer alive until the
    ///          next call. The first registration imports as `Discard`.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] requiredBytes Bytes the frame will touch (clamped to `maxSize`).
    /// @param[in] restAccess Access the buffer is left in between frames.
    /// @return The imported buffer, or an invalid handle when uninitialized or growth failed.
    [[nodiscard]] RDGBufferHandle
        registerBuffer(RDGBuilder& builder, UInt32 requiredBytes, rhi::sync::ResourceAccess restAccess) noexcept;

    /// @brief Returns whether the backing is sparse.
    /// @return True in sparse mode.
    [[nodiscard]] bool isSparse() const noexcept
    {
        return m_isSparse;
    }

    /// @brief Returns whether `initialize()` succeeded.
    /// @return True when a buffer exists.
    [[nodiscard]] bool isInitialized() const noexcept
    {
        return m_buffer.isValid();
    }

    /// @brief Returns the bytes addressable through `getBuffer()`: the reservation (sparse) or the buffer size.
    /// @return Capacity in bytes.
    [[nodiscard]] UInt32 getCapacity() const noexcept;

    /// @brief Returns the bytes backed by memory: the last queued commit (sparse) or the buffer size.
    /// @return Committed bytes.
    [[nodiscard]] UInt32 getCommittedSize() const noexcept;

    /// @brief Returns the largest size the buffer may reach (`maxSize` given to `initialize()`).
    /// @return Maximum size in bytes.
    [[nodiscard]] UInt32 getMaxSize() const noexcept
    {
        return m_maxSize;
    }

    /// @brief Returns the current backing buffer (replaced by fallback growth).
    /// @return The buffer, or null when uninitialized.
    [[nodiscard]] rhi::resource::Buffer* getBuffer() const noexcept
    {
        return m_buffer.get();
    }

private:
    rhi::resource::BufferRef m_buffer{};    ///< Live backing buffer.
    rhi::resource::BufferRef m_retired{};   ///< Pre-growth buffer, the source of this frame's grow copy.
    const char* m_name{ "RDGReservedBuffer" };
    rhi::resource::BufferUsageFlags m_usage{ rhi::resource::BufferUsageFlags::None };
    UInt32 m_stride{ 0u };
    UInt32 m_maxSize{ 0u };
    UInt32 m_committedSize{ 0u };
    bool m_isSparse{ false };
    bool m_isNew{ false };
};

}   // namespace gp::rdg
