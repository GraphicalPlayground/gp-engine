// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandForward.hpp"
#include "concepts/Memory.hpp"
#include "containers/strings/Name.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep

namespace gp::rdg
{

/// @brief Fixed ring of CPU-readable buffers carrying GPU data back to the CPU without waiting on the GPU.
/// @details Each frame, the graph copies GPU data into the next slot (`enqueue` or `importNextSlot`). The slot is read
///          `kReadLatencyFrames` frames later, when the frame that wrote it has retired, so the CPU never stalls on
///          work still in flight. There are `kMaxFramesInFlight + 1` slots: a slot written at frame `F` stays untouched
///          until it is read at `F + kMaxFramesInFlight`, whether the caller reads before or after enqueuing that
///          frame. Reads are FIFO: `tryRead` returns the oldest retired slot. When every slot is pending, the next
///          enqueue overwrites the oldest unread one.
/// @note Byte-oriented core of `RDGReadbackRing<T>`; use it directly for variable-size payloads. Render thread only.
///       If the graph that recorded a slot was never executed, that slot holds stale data when read.
class GP_RDG_API RDGReadbackBufferRing final
{
public:
    /// @brief Number of slots in the ring.
    static constexpr gp::UInt32 kSlotCount = kMaxFramesInFlight + 1u;

    /// @brief Frames between writing a slot and reading it.
    static constexpr gp::UInt64 kReadLatencyFrames = kMaxFramesInFlight;

public:
    /// @brief Constructs an empty ring; `initialize()` creates the slot buffers.
    RDGReadbackBufferRing() noexcept = default;

    /// @brief Releases the slot buffers (their GPU memory goes to the deferred deletion queue).
    ~RDGReadbackBufferRing() noexcept = default;

    RDGReadbackBufferRing(const RDGReadbackBufferRing&) = delete;
    RDGReadbackBufferRing& operator=(const RDGReadbackBufferRing&) = delete;
    RDGReadbackBufferRing(RDGReadbackBufferRing&&) = delete;
    RDGReadbackBufferRing& operator=(RDGReadbackBufferRing&&) = delete;

public:
    /// @brief Creates `kSlotCount` CPU-readable buffers of `slotBytes` bytes and empties the ring.
    /// @details Releases the previous slots first, so it also resizes a live ring.
    /// @param[in,out] cmdList Command list creating the buffers.
    /// @param[in] name Diagnostic name of the slot buffers, the imported graph buffers, and the copy pass.
    /// @param[in] slotBytes Bytes per slot; must be non-zero.
    /// @return True if every slot was created; false leaves the ring released.
    bool initialize(rhi::command::CommandListBase& cmdList, gp::Name name, gp::UInt32 slotBytes) noexcept;

    /// @brief Releases the slot buffers and forgets every pending slot.
    void release() noexcept;

    /// @brief Checks whether `initialize()` succeeded and `release()` has not run since.
    /// @return True when the ring can enqueue and read.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Returns the bytes per slot.
    /// @return Slot size given to `initialize()`, or `0` when released.
    [[nodiscard]] gp::UInt32 getSlotBytes() const noexcept;

    /// @brief Returns the number of slots written and not read yet.
    /// @return Pending slot count in `[0, kSlotCount]`.
    [[nodiscard]] gp::UInt32 getPendingCount() const noexcept;

    /// @brief Claims the next slot for this frame and imports it into the graph as a `CopyDest` buffer.
    /// @details Stamps the slot with `builder.getFrameIndex()`. The caller writes the returned buffer with copy passes
    ///          (for example several `addCopyBufferPass` regions gathering scattered counters). Writes to an imported
    ///          buffer are culling roots, so those passes always run.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @return Handle of the slot in the active graph, or invalid if the ring is released or the import failed (no
    ///         slot is claimed then).
    [[nodiscard]] RDGBufferHandle importNextSlot(RDGBuilder& builder) noexcept;

    /// @brief Claims the next slot and adds a pass copying `getSlotBytes()` bytes of `source` into it.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @param[in] source Buffer holding the data to read back.
    /// @param[in] sourceOffset Byte offset of the data in `source`.
    /// @return Handle of the copy pass, or invalid if no slot could be claimed or the copy range is out of bounds.
    RDGPassHandle enqueue(RDGBuilder& builder, RDGBufferHandle source, gp::UInt64 sourceOffset = 0u) noexcept;

    /// @brief Copies the oldest pending slot into `outBytes` once its frame has retired, then frees the slot.
    /// @param[in] currentFrameIndex Frame index of the frame being recorded (same counter as `beginGraph`).
    /// @param[out] outBytes Destination; must hold at least `getSlotBytes()` bytes.
    /// @return True if a slot was read; false if none is pending, the oldest is younger than `kReadLatencyFrames`,
    ///         `outBytes` is too small, or the slot could not be mapped (the slot stays pending then).
    bool tryRead(gp::UInt64 currentFrameIndex, gp::VectorView<gp::UInt8> outBytes) noexcept;

private:
    /// @brief One CPU-readable slot and the frame that last wrote it.
    struct Slot
    {
        rhi::resource::BufferRef buffer{};
        gp::UInt64 frameIndex{ 0u };
    };

    Slot m_slots[kSlotCount]{};
    gp::Name m_name{};
    gp::UInt32 m_slotBytes{ 0u };
    gp::UInt32 m_writeIndex{ 0u };
    gp::UInt32 m_pendingCount{ 0u };
};

/// @brief Typed readback ring: one trivially copyable `InPayload` per slot.
/// @details Thin facade over `RDGReadbackBufferRing` sized to `sizeof(InPayload)`; see it for latency and ordering.
/// @tparam InPayload GPU-visible payload layout, copied byte for byte.
template <typename InPayload>
class RDGReadbackRing final
{
    static_assert(gp::concepts::IsTriviallyCopyable<InPayload>, "Readback payloads are copied byte for byte.");

public:
    /// @brief Creates the slots, sized to one `InPayload` each.
    /// @param[in,out] cmdList Command list creating the buffers.
    /// @param[in] name Diagnostic name of the slots and the copy pass.
    /// @return True if every slot was created.
    bool initialize(rhi::command::CommandListBase& cmdList, const gp::Name name) noexcept
    {
        return m_ring.initialize(cmdList, name, static_cast<gp::UInt32>(sizeof(InPayload)));
    }

    /// @copydoc RDGReadbackBufferRing::release()
    void release() noexcept
    {
        m_ring.release();
    }

    /// @copydoc RDGReadbackBufferRing::isValid()
    [[nodiscard]] bool isValid() const noexcept
    {
        return m_ring.isValid();
    }

    /// @copydoc RDGReadbackBufferRing::getPendingCount()
    [[nodiscard]] gp::UInt32 getPendingCount() const noexcept
    {
        return m_ring.getPendingCount();
    }

    /// @copydoc RDGReadbackBufferRing::importNextSlot()
    [[nodiscard]] RDGBufferHandle importNextSlot(RDGBuilder& builder) noexcept
    {
        return m_ring.importNextSlot(builder);
    }

    /// @brief Claims the next slot and adds a pass copying one `InPayload` from `source` into it.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @param[in] source Buffer holding the payload.
    /// @param[in] sourceOffset Byte offset of the payload in `source`.
    /// @return Handle of the copy pass, or invalid on failure.
    RDGPassHandle
        enqueue(RDGBuilder& builder, const RDGBufferHandle source, const gp::UInt64 sourceOffset = 0u) noexcept
    {
        return m_ring.enqueue(builder, source, sourceOffset);
    }

    /// @brief Reads the oldest retired payload.
    /// @param[in] currentFrameIndex Frame index of the frame being recorded.
    /// @param[out] outPayload Receives the payload; untouched when false is returned.
    /// @return True if a payload was read.
    bool tryRead(const gp::UInt64 currentFrameIndex, InPayload& outPayload) noexcept
    {
        return m_ring.tryRead(
            currentFrameIndex, gp::VectorView<gp::UInt8>(reinterpret_cast<gp::UInt8*>(&outPayload), sizeof(InPayload))
        );
    }

private:
    RDGReadbackBufferRing m_ring{};
};

}   // namespace gp::rdg
