// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "storage/ChunkAllocator.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "EcsTypes.hpp"

namespace gp::ecs
{

ChunkAllocator::ChunkAllocator(const UInt32 chunksPerPage) noexcept
    : m_chunksPerPage(chunksPerPage)
{
    GP_ASSERT(chunksPerPage > 0u, "A chunk page must hold at least one chunk.");
}

ChunkAllocator::~ChunkAllocator() noexcept
{
    GP_ASSERT(m_allocatedCount == 0u, "Chunks are still alive when their allocator is destroyed.");
}

void* ChunkAllocator::allocate() noexcept
{
    for (gp::memory::PoolAllocator& page: m_pages)
    {
        if (page.getFreeBlockCount() > 0u)
        {
            void* const chunk = page.allocate(kChunkSizeBytes, kComponentColumnAlignment);
            ++m_allocatedCount;
            return chunk;
        }
    }

    gp::memory::PoolAllocator& page = m_pages.emplaceBack(
        static_cast<gp::USize>(kChunkSizeBytes),
        static_cast<gp::USize>(m_chunksPerPage),
        kComponentColumnAlignment,
        nullptr,
        "ecs.Chunks"
    );
    if (!page.isValid())
    {
        m_pages.popBack();
        return nullptr;
    }

    void* const chunk = page.allocate(kChunkSizeBytes, kComponentColumnAlignment);
    ++m_allocatedCount;
    return chunk;
}

void ChunkAllocator::free(void* const chunk) noexcept
{
    if (chunk == nullptr)
    {
        return;
    }

    for (gp::memory::PoolAllocator& page: m_pages)
    {
        if (page.owns(chunk))
        {
            page.deallocate(chunk, kChunkSizeBytes, kComponentColumnAlignment);
            --m_allocatedCount;
            return;
        }
    }

    GP_ASSERT(false, "Chunk was not allocated by this allocator.");
}

UInt32 ChunkAllocator::getAllocatedCount() const noexcept
{
    return m_allocatedCount;
}

UInt32 ChunkAllocator::getPageCount() const noexcept
{
    return static_cast<UInt32>(m_pages.size());
}

}   // namespace gp::ecs
