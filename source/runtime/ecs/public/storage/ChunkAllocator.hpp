// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/BitArray.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "memory/allocators/PoolAllocator.hpp"

namespace gp::ecs
{

/// @brief Hands out raw `kChunkSizeBytes` blocks, aligned to a cache line, for archetype chunks.
/// @details Memory comes in pages: each page is one slab of `chunksPerPage` blocks with a `PoolAllocator` free list
///          threaded through it, so no chunk ever goes back to the OS heap on its own. Both directions are O(1) in the
///          page count:
///          - `allocate()` takes the first page from a free-page bit mask (one bit per page, scanned a word at a time).
///          - `free()` finds the owning page through an address directory: buckets of `floorLog2(pageBytes)` bits
///            map an address to the (at most two) pages that overlap the bucket.
///          A new page is added only when every page is full; pages are released when the allocator is destroyed.
/// @note Not thread-safe. Chunks are allocated and freed only by structural changes, which run on one thread (direct
///       `World` calls or `EntityCommandBuffer` playback).
class GP_ECS_API ChunkAllocator final
{
public:
    /// @brief Builds an empty allocator; no memory is reserved until the first `allocate()`.
    /// @param[in] chunksPerPage Number of chunks reserved per page. Must be at least 1.
    explicit ChunkAllocator(const UInt32 chunksPerPage = 64u) noexcept;

    /// @brief Copying and moving are disabled; chunks belong to exactly one allocator.
    ChunkAllocator(const ChunkAllocator&) = delete;
    ChunkAllocator& operator=(const ChunkAllocator&) = delete;
    ChunkAllocator(ChunkAllocator&&) = delete;
    ChunkAllocator& operator=(ChunkAllocator&&) = delete;

    /// @brief Releases every page. All chunks must have been freed.
    ~ChunkAllocator() noexcept;

    /// @brief Allocates one chunk-sized block.
    /// @return A `kChunkSizeBytes` block aligned to `kComponentColumnAlignment`, uninitialized; `nullptr` if a new
    ///         page could not be allocated.
    [[nodiscard]] void* allocate() noexcept;

    /// @brief Returns a block to the page it came from.
    /// @param[in] chunk A block returned by `allocate()` and not freed yet. `nullptr` is ignored.
    void free(void* const chunk) noexcept;

    /// @brief Returns the number of blocks currently handed out.
    /// @return Live chunk count.
    [[nodiscard]] UInt32 getAllocatedCount() const noexcept;

    /// @brief Returns the number of pages reserved so far.
    /// @return Page count.
    [[nodiscard]] UInt32 getPageCount() const noexcept;

    /// @brief Returns the page a block belongs to, in O(1).
    /// @param[in] chunk Any address inside a page.
    /// @return Page index, or `kInvalidPage` if no page of this allocator holds `chunk`.
    [[nodiscard]] UInt32 findPage(const void* const chunk) const noexcept;

    /// @brief Sentinel page index.
    static constexpr UInt32 kInvalidPage = 0xFFFFFFFFu;

private:
    /// @brief One slab of `m_chunksPerPage` blocks and the free list threaded through it.
    struct Page
    {
        UInt8* memory{ nullptr };         //<! Slab start; owned by the allocator.
        gp::memory::PoolAllocator pool;   //<! Free list over `memory`.
    };

    /// @brief The (at most two) pages overlapping one directory bucket.
    struct PageBucket
    {
        UInt32 pages[2]{ kInvalidPage, kInvalidPage };
    };

    /// @brief Reserves one more page and indexes it.
    /// @return Index of the new page, or `kInvalidPage` on allocation failure.
    UInt32 addPage() noexcept;

private:
    gp::Vector<Page> m_pages;
    gp::BitArray<> m_pagesWithFreeChunks;   //<! Bit `i` set while page `i` has a free block: O(words) search.
    /// @brief Pointer-to-page directory keyed by `address >> m_bucketShift`. A bucket is no larger than a page, so at
    ///        most two disjoint pages overlap it, and a page touches at most three buckets.
    gp::Map<UIntPtr, PageBucket> m_pageDirectory;
    USize m_pageBytes{ 0u };
    UInt32 m_bucketShift{ 0u };   //<! `floorLog2(m_pageBytes)`.
    UInt32 m_chunksPerPage{ 0u };
    UInt32 m_allocatedCount{ 0u };
};

}   // namespace gp::ecs
