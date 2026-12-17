// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Stable id of a `GpuTlsfAllocator` range; survives compaction (the offset behind it does not).
using GpuTlsfHandle = UInt32;

/// @brief `GpuTlsfHandle` value meaning "no allocation".
inline constexpr GpuTlsfHandle kInvalidGpuTlsfHandle = 0xFFFFFFFFu;

/// @brief One relocation of a compaction: the GPU must copy `size` bytes from `srcOffset` to `dstOffset`.
/// @details `dstOffset <= srcOffset` always (left compaction); the ranges overlap when the hole was smaller than the
///          allocation. Byte units, multiples of the allocator alignment.
struct GpuTlsfMove
{
    UInt32 srcOffset{ 0u };   ///< Byte offset the range lived at.
    UInt32 dstOffset{ 0u };   ///< Byte offset it lives at now.
    UInt32 size{ 0u };        ///< Bytes to copy.
};

/// @brief Byte-range allocator for one GPU buffer whose ranges can be compacted to the left by GPU copies.
/// @details A two-level segregated-fit (`gp::memory::OffsetAllocator`) hands out ranges; callers keep a stable
///          `GpuTlsfHandle` and read the current offset with `getOffset()`. `compact()` walks the live ranges in
///          address order and slides each one onto the end of the packed prefix until a byte budget is spent, returning
///          the `GpuTlsfMove` list `addGpuTlsfCopyPass()` replays on the GPU. Packing lowers `getUsedExtent()`, which
///          is what a reserved (sparse) buffer has to keep committed.
/// @note Not thread-safe. Sizes are rounded up to the alignment given at construction. The node budget doubles on
/// demand
///       and `grow()` raises the capacity; both rebuild the allocator in place, so offsets never change except through
///       `compact()`.
class GP_RENDERER_API GpuTlsfAllocator final
{
public:
    /// @brief Creates an empty allocator.
    /// @param[in] capacityInBytes Addressable bytes (the buffer's reserved size).
    /// @param[in] initialMaxAllocations Initial live range budget (doubled when exhausted).
    /// @param[in] alignment Size and offset granularity in bytes; a power of two `>= 4`.
    GpuTlsfAllocator(UInt32 capacityInBytes, UInt32 initialMaxAllocations, UInt32 alignment = 16u) noexcept;

    /// @brief Destroys the allocator.
    ~GpuTlsfAllocator() noexcept;

    GpuTlsfAllocator(const GpuTlsfAllocator&) = delete;
    GpuTlsfAllocator& operator=(const GpuTlsfAllocator&) = delete;
    GpuTlsfAllocator(GpuTlsfAllocator&&) = delete;
    GpuTlsfAllocator& operator=(GpuTlsfAllocator&&) = delete;

    /// @brief Allocates `sizeInBytes` (rounded up to the alignment).
    /// @param[in] sizeInBytes Requested bytes; zero fails.
    /// @return A handle, or `kInvalidGpuTlsfHandle` when no free region fits or the budget is spent.
    [[nodiscard]] GpuTlsfHandle allocate(UInt32 sizeInBytes) noexcept;

    /// @brief Raises the capacity, keeping every live range at its offset (the buffer grows by copy behind it).
    /// @param[in] newCapacityInBytes New capacity; ignored when not larger than the current one.
    void grow(UInt32 newCapacityInBytes) noexcept;

    /// @brief Releases a range; invalid or stale handles are ignored.
    /// @param[in] handle Handle from `allocate()`.
    void free(GpuTlsfHandle handle) noexcept;

    /// @brief Slides live ranges left onto the packed prefix until `maxBytesToMove` would be exceeded.
    /// @details Ranges already in place cost nothing. A range larger than the remaining budget stops the walk, so the
    ///          moves always form a prefix of the address order and replaying them in order is hazard-free.
    /// @param[in] maxBytesToMove Copy budget for this call.
    /// @param[out] outMoves Receives the moves in ascending `dstOffset` order (cleared first).
    /// @return Bytes moved.
    UInt32 compact(UInt32 maxBytesToMove, gp::Vector<GpuTlsfMove>& outMoves) noexcept;

    /// @brief Returns the current byte offset of a live range.
    /// @param[in] handle Live handle.
    /// @return Byte offset, or `0xFFFFFFFF` for an invalid handle.
    [[nodiscard]] UInt32 getOffset(GpuTlsfHandle handle) const noexcept;

    /// @brief Returns the aligned byte size of a live range.
    /// @param[in] handle Live handle.
    /// @return Bytes, or `0` for an invalid handle.
    [[nodiscard]] UInt32 getSize(GpuTlsfHandle handle) const noexcept;

    /// @brief Returns one past the last byte of the highest live range (what a sparse buffer must keep committed).
    /// @return Byte extent, `0` when empty.
    [[nodiscard]] UInt32 getUsedExtent() const noexcept;

    /// @brief Returns the bytes held by live ranges.
    /// @return Allocated bytes.
    [[nodiscard]] UInt32 getAllocatedBytes() const noexcept
    {
        return m_allocatedBytes;
    }

    /// @brief Returns the addressable bytes.
    /// @return Capacity in bytes.
    [[nodiscard]] UInt32 getCapacity() const noexcept
    {
        return m_capacityInBytes;
    }

    /// @brief Returns the number of live ranges.
    /// @return Live range count.
    [[nodiscard]] UInt32 getAllocationCount() const noexcept
    {
        return m_liveCount;
    }

    /// @brief Fraction of the used extent that is holes: `1 - allocated / usedExtent` (0 when packed or empty).
    /// @return Fragmentation in `[0, 1]`.
    [[nodiscard]] Float32 getFragmentation() const noexcept;

private:
    /// @brief Rebuilds the segregated-fit allocator with a new capacity and node budget, re-placing every live range at
    ///        its current offset (`OffsetAllocator::allocateAt` in address order).
    /// @param[in] capacityInBytes New capacity (`>=` the used extent).
    /// @param[in] maxAllocations New live range budget (`>=` the live count).
    void rebuild(UInt32 capacityInBytes, UInt32 maxAllocations) noexcept;

    /// @brief Fills `m_order` with the live handles sorted by offset.
    void sortLiveByOffset() noexcept;

    /// @brief Live range of one handle.
    struct Entry
    {
        memory::OffsetAllocation allocation{};   ///< Allocator range in alignment units (invalid when free).
        UInt32 units{ 0u };                      ///< Size in alignment units.
    };

    gp::UniquePtr<memory::OffsetAllocator> m_allocator{};
    gp::Vector<Entry> m_entries{};               ///< Indexed by handle.
    gp::Vector<GpuTlsfHandle> m_freeHandles{};   ///< Recycled handles.
    gp::Vector<GpuTlsfHandle> m_order{};         ///< Scratch: live handles sorted by offset during `compact()`.
    UInt32 m_capacityInBytes{ 0u };
    UInt32 m_alignment{ 16u };
    UInt32 m_alignmentShift{ 4u };
    UInt32 m_maxAllocations{ 0u };
    UInt32 m_allocatedBytes{ 0u };
    UInt32 m_liveCount{ 0u };
};

}   // namespace gp::renderer
