// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::memory
{

/// @brief Result of `OffsetAllocator::allocate()`: a range start plus the opaque handle needed to free it.
struct OffsetAllocation
{
public:
    static constexpr UInt32 kNoSpace = 0xFFFFFFFFu;   //<! Sentinel stored in both fields of a failed allocation.

    UInt32 offset{ kNoSpace };                        //<! First element of the allocated range, in the caller's units.
    UInt32 metadata{ kNoSpace };                      //<! Internal node index; pass the whole struct back to `free()`.

public:
    /// @brief Checks whether the allocation succeeded.
    /// @return True if `offset` holds a real range start.
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return offset != kNoSpace;
    }
};

/// @brief Free-space summary returned by `OffsetAllocator::storageReport()`.
struct OffsetAllocatorStorageReport
{
    UInt32 totalFreeSpace{ 0u };      //<! Sum of every free region, fragmented or not.
    UInt32 largestFreeRegion{ 0u };   //<! Largest size that `allocate()` is guaranteed to satisfy right now.
};

/// @brief O(1) range allocator over `[0, size)`: hands out offsets, owns no memory.
/// @details Two-level segregated fit (TLSF), after Sebastian Aaltonen's public `OffsetAllocator` design:
///          - Free regions are sorted into 256 bins keyed by an 8-bit float of their size (5-bit exponent, 3-bit
///            mantissa), so bin boundaries are at most 12.5% apart at every scale.
///          - A 32-bit mask flags non-empty bin groups and one 8-bit mask per group flags non-empty bins. Finding a
///            bin large enough for a request is two `countTrailingZeros`, independent of the number of free regions.
///          - Every region (free or used) is a node in an address-ordered neighbor list, so `free()` merges with the
///            free neighbors on both sides in O(1).
///          The units are whatever the caller uses: bytes of a GPU buffer, vertices of a geometry pool, or slots of a
///          bindless descriptor table.
/// @note A free region is binned by its size rounded *down* and a request is matched by its size rounded *up*, so a
///       region whose size is not exactly representable cannot always be handed out whole. `storageReport()`
///       returns the size that is guaranteed to fit.
/// @note Not thread-safe. All internal storage is allocated once at construction.
class GP_CORE_API OffsetAllocator final
{
public:
    /// @brief Builds an allocator managing `[0, size)`.
    /// @param[in] size Number of units to manage.
    /// @param[in] maxAllocations Node budget: live allocations plus free regions can never exceed it. Must be at
    ///            least 1.
    OffsetAllocator(const UInt32 size, const UInt32 maxAllocations) noexcept;

    /// @brief Copying and moving are disabled; offsets handed out belong to exactly one allocator.
    OffsetAllocator(const OffsetAllocator&) = delete;
    OffsetAllocator& operator=(const OffsetAllocator&) = delete;
    OffsetAllocator(OffsetAllocator&&) = delete;
    OffsetAllocator& operator=(OffsetAllocator&&) = delete;

    /// @brief Default destructor.
    ~OffsetAllocator() noexcept = default;

    /// @brief Allocates a contiguous range.
    /// @param[in] size Number of units requested. Zero always fails.
    /// @return The allocation, or one with `isValid() == false` if no free region is large enough or the node budget
    ///         is exhausted.
    [[nodiscard]] OffsetAllocation allocate(const UInt32 size) noexcept;

    /// @brief Allocates exactly `[offset, offset + size)`, which must lie inside one free region.
    /// @details Splits that region into up to three nodes (free head, used range, free tail). Compaction uses it to
    ///          place a moved allocation at its packed address, which `allocate()` cannot choose.
    /// @note O(free regions): walks the bins. Meant for rare relocation, not the per-frame allocation path.
    /// @param[in] offset First unit of the range.
    /// @param[in] size Number of units. Zero always fails.
    /// @return The allocation, or one with `isValid() == false` if the range is not wholly free or the node budget is
    ///         exhausted (the allocator is then unchanged).
    [[nodiscard]] OffsetAllocation allocateAt(const UInt32 offset, const UInt32 size) noexcept;

    /// @brief Returns a range to the allocator and merges it with free neighbors.
    /// @param[in] allocation A valid allocation from this allocator that was not freed yet. An invalid allocation is
    ///            ignored.
    void free(const OffsetAllocation allocation) noexcept;

    /// @brief Releases every allocation at once, leaving one free region covering the whole range.
    void reset() noexcept;

    /// @brief Summarizes the free space.
    /// @return Total free space and the largest size guaranteed to fit.
    [[nodiscard]] OffsetAllocatorStorageReport storageReport() const noexcept;

    /// @brief Returns the size of the managed range.
    /// @return Number of units managed.
    [[nodiscard]] constexpr UInt32 getSize() const noexcept
    {
        return m_size;
    }

private:
    static constexpr UInt32 kTopBinCount = 32u;
    static constexpr UInt32 kBinsPerLeaf = 8u;
    static constexpr UInt32 kLeafBinCount = kTopBinCount * kBinsPerLeaf;
    static constexpr UInt32 kUnused = 0xFFFFFFFFu;

    /// @brief One region of the range, free or used.
    struct Node
    {
        UInt32 dataOffset{ 0u };          //<! Region start.
        UInt32 dataSize{ 0u };            //<! Region size.
        UInt32 binListPrev{ kUnused };    //<! Previous free node in the same bin.
        UInt32 binListNext{ kUnused };    //<! Next free node in the same bin.
        UInt32 neighborPrev{ kUnused };   //<! Region just below in address order.
        UInt32 neighborNext{ kUnused };   //<! Region just above in address order.
        bool isUsed{ false };             //<! True while the region is allocated.
    };

private:
    /// @brief Takes a node from the free-node stack, fills it with a free region and pushes it onto its bin.
    /// @param[in] size Region size.
    /// @param[in] dataOffset Region start.
    /// @return Index of the new node.
    UInt32 insertNodeIntoBin(const UInt32 size, const UInt32 dataOffset) noexcept;

    /// @brief Unlinks a free node from its bin and returns it to the free-node stack.
    /// @param[in] nodeIndex Node to remove.
    void removeNodeFromBin(const UInt32 nodeIndex) noexcept;

private:
    UInt32 m_size{ 0u };
    UInt32 m_maxAllocations{ 0u };
    UInt32 m_freeStorage{ 0u };
    UInt32 m_freeNodeCount{ 0u };
    UInt32 m_usedBinsTop{ 0u };
    UInt8 m_usedBins[kTopBinCount]{};
    UInt32 m_binIndices[kLeafBinCount]{};
    Vector<Node> m_nodes;
    Vector<UInt32> m_freeNodes;
};

}   // namespace gp::memory
