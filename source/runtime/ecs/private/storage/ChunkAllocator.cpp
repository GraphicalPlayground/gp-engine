// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "storage/ChunkAllocator.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "EcsTypes.hpp"
#include "maths/base/Bitwise.hpp"
#include "memory/GlobalMemory.hpp"

namespace gp::ecs
{

ChunkAllocator::ChunkAllocator(const UInt32 chunksPerPage) noexcept
    : m_pageBytes(static_cast<USize>(chunksPerPage) * kChunkSizeBytes)
    , m_bucketShift(static_cast<UInt32>(gp::math::floorLog2(static_cast<USize>(chunksPerPage) * kChunkSizeBytes)))
    , m_chunksPerPage(chunksPerPage)
{
    GP_ASSERT(chunksPerPage > 0u, "A chunk page must hold at least one chunk.");
}

ChunkAllocator::~ChunkAllocator() noexcept
{
    GP_ASSERT(m_allocatedCount == 0u, "Chunks are still alive when their allocator is destroyed.");
    gp::memory::Malloc* const malloc = gp::memory::getActiveMalloc();
    for (Page& page: m_pages)
    {
        page.pool = gp::memory::PoolAllocator{};
        malloc->deallocate(page.memory);
    }
}

void* ChunkAllocator::allocate() noexcept
{
    USize pageIndex = m_pagesWithFreeChunks.findFirstSet();
    if (pageIndex == gp::BitArray<>::npos)
    {
        pageIndex = addPage();
        if (pageIndex == kInvalidPage)
        {
            return nullptr;
        }
    }

    gp::memory::PoolAllocator& pool = m_pages[pageIndex].pool;
    void* const chunk = pool.allocate(kChunkSizeBytes, kComponentColumnAlignment);
    if (pool.getFreeBlockCount() == 0u)
    {
        m_pagesWithFreeChunks.clearBit(pageIndex);
    }
    ++m_allocatedCount;
    return chunk;
}

void ChunkAllocator::free(void* const chunk) noexcept
{
    if (chunk == nullptr)
    {
        return;
    }

    const UInt32 pageIndex = findPage(chunk);
    if (pageIndex == kInvalidPage)
    {
        GP_ASSERT(false, "Chunk was not allocated by this allocator.");
        return;
    }

    m_pages[pageIndex].pool.deallocate(chunk, kChunkSizeBytes, kComponentColumnAlignment);
    m_pagesWithFreeChunks.set(pageIndex);
    --m_allocatedCount;
}

UInt32 ChunkAllocator::getAllocatedCount() const noexcept
{
    return m_allocatedCount;
}

UInt32 ChunkAllocator::getPageCount() const noexcept
{
    return static_cast<UInt32>(m_pages.size());
}

UInt32 ChunkAllocator::findPage(const void* const chunk) const noexcept
{
    const UIntPtr address = reinterpret_cast<UIntPtr>(chunk);
    const PageBucket* const bucket = m_pageDirectory.findPtr(address >> m_bucketShift);
    if (bucket == nullptr)
    {
        return kInvalidPage;
    }

    for (const UInt32 pageIndex: bucket->pages)
    {
        if (pageIndex == kInvalidPage)
        {
            continue;
        }
        const UIntPtr begin = reinterpret_cast<UIntPtr>(m_pages[pageIndex].memory);
        if (address >= begin && address < begin + m_pageBytes)
        {
            return pageIndex;
        }
    }
    return kInvalidPage;
}

UInt32 ChunkAllocator::addPage() noexcept
{
    UInt8* const memory =
        static_cast<UInt8*>(gp::memory::getActiveMalloc()->tryAllocate(m_pageBytes, kComponentColumnAlignment));
    if (memory == nullptr)
    {
        return kInvalidPage;
    }

    const UInt32 pageIndex = static_cast<UInt32>(m_pages.size());
    Page& page = m_pages.emplaceBack();
    page.memory = memory;
    page.pool = gp::memory::PoolAllocator(
        memory, m_pageBytes, static_cast<USize>(kChunkSizeBytes), kComponentColumnAlignment, "ecs.Chunks"
    );
    GP_ASSERT(page.pool.getBlockCount() == m_chunksPerPage, "A chunk page must hold exactly chunksPerPage blocks.");
    m_pagesWithFreeChunks.pushBack(true);

    // Index every bucket the slab overlaps (at most three, since a bucket is no larger than a page).
    const UIntPtr first = reinterpret_cast<UIntPtr>(memory) >> m_bucketShift;
    const UIntPtr last = (reinterpret_cast<UIntPtr>(memory) + m_pageBytes - 1u) >> m_bucketShift;
    for (UIntPtr key = first; key <= last; ++key)
    {
        PageBucket* const bucket = m_pageDirectory.findPtr(key);
        if (bucket == nullptr)
        {
            PageBucket created{};
            created.pages[0] = pageIndex;
            m_pageDirectory.insert(key, created);
            continue;
        }
        GP_ASSERT(bucket->pages[1] == kInvalidPage, "A directory bucket overlaps more than two pages.");
        bucket->pages[1] = pageIndex;
    }
    return pageIndex;
}

}   // namespace gp::ecs
