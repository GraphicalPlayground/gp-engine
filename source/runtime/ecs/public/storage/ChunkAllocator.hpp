// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "memory/allocators/PoolAllocator.hpp"

namespace gp::ecs
{

/// @brief Hands out raw `kChunkSizeBytes` blocks, aligned to a cache line, for archetype chunks.
/// @details Memory comes in pages: each page is one `PoolAllocator` slab of `chunksPerPage` blocks, so a chunk is
///          popped from an intrusive free list in O(1) and no chunk ever goes back to the OS heap on its own. A new
///          page is added only when every page is full; pages are released when the allocator is destroyed.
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

private:
    // shortcut: allocate/free scan the pages linearly (one page = 64 chunks = 1 MiB by default), switch to a
    // page-with-free-space list if worlds grow past a few hundred pages.
    gp::Vector<gp::memory::PoolAllocator> m_pages;
    UInt32 m_chunksPerPage{ 0u };
    UInt32 m_allocatedCount{ 0u };
};

}   // namespace gp::ecs
