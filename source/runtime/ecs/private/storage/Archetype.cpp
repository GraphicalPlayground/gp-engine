// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "storage/Archetype.hpp"
#include "component/ComponentRegistry.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "storage/ChunkAllocator.hpp"
#include <new>   // IWYU pragma: keep

namespace gp::ecs
{

namespace
{

/// @brief Lays out the columns for `capacity` rows and reports whether they fit in one chunk.
/// @param[in,out] columns Columns whose `offset` is rewritten.
/// @param[in] capacity Candidate rows per chunk.
/// @return True if the last column ends within `kChunkSizeBytes`.
bool layoutColumns(gp::Vector<ArchetypeColumn>& columns, const UInt32 capacity) noexcept
{
    UInt64 offset = kChunkHeaderSizeBytes + static_cast<UInt64>(capacity) * sizeof(Entity);
    for (ArchetypeColumn& column: columns)
    {
        offset = gp::memory::align(offset, kComponentColumnAlignment);
        column.offset = static_cast<UInt32>(offset);
        offset += static_cast<UInt64>(capacity) * column.size;
    }
    return offset <= kChunkSizeBytes;
}

}   // namespace

Archetype::Archetype(
    const ArchetypeId id, const ComponentSet& signature, const ComponentRegistry& registry, ChunkAllocator& allocator
) noexcept
    : m_signature(signature)
    , m_allocator(&allocator)
    , m_id(id)
{
    GP_ASSERT(signature.countSetBits() <= kMaxComponentsPerArchetype, "Too many components in one archetype.");

    m_columnByComponent.fill(kNoColumn);

    UInt32 rowBytes = sizeof(Entity);
    m_columns.reserve(signature.countSetBits());
    for (gp::USize bit = signature.findFirstSet(); bit != ComponentSet::npos; bit = signature.findFirstSet(bit + 1u))
    {
        const ComponentId componentId = static_cast<ComponentId>(bit);
        const UInt32 size = registry.getInfo(componentId).size;
        m_columnByComponent[componentId] = static_cast<UInt8>(m_columns.size());
        m_columns.pushBack(ArchetypeColumn{ componentId, size, 0u });
        rowBytes += size;
    }

    // The ideal capacity ignores the up-to-63 bytes of padding before each column; trim rows until the padding fits.
    m_chunkCapacity = (kChunkSizeBytes - kChunkHeaderSizeBytes) / rowBytes;
    while (m_chunkCapacity > 0u && !layoutColumns(m_columns, m_chunkCapacity))
    {
        --m_chunkCapacity;
    }
    GP_ASSERT(m_chunkCapacity > 0u, "One row of this archetype does not fit in a chunk.");
}

Archetype::~Archetype() noexcept
{
    for (Chunk* const chunk: m_chunks)
    {
        m_allocator->free(chunk);
    }
}

ChunkRow Archetype::addRow(const Entity entity, const ChangeVersion version) noexcept
{
    if (m_chunks.isEmpty() || m_chunks.back()->count == m_chunkCapacity)
    {
        void* const block = m_allocator->allocate();
        if (block == nullptr)
        {
            return ChunkRow{};
        }

        Chunk* const chunk = new (block) Chunk{};
        chunk->archetype = this;
        m_chunks.pushBack(chunk);
    }

    Chunk* const chunk = m_chunks.back();
    const UInt32 row = chunk->count++;
    getEntities(*chunk)[row] = entity;
    for (UInt32 column = 0u; column < getColumnCount(); ++column)
    {
        chunk->markColumnWritten(column, version);
    }

    ++m_entityCount;
    return ChunkRow{ chunk, row };
}

Entity Archetype::removeRow(const ChunkRow location, const ChangeVersion version) noexcept
{
    GP_ASSERT(location.chunk != nullptr && location.chunk->archetype == this, "Row does not belong to this archetype.");
    GP_ASSERT(location.row < location.chunk->count, "Row is out of range.");

    Chunk* const lastChunk = m_chunks.back();
    const UInt32 lastRow = lastChunk->count - 1u;

    Entity movedEntity = Entity::invalid();
    if (location.chunk != lastChunk || location.row != lastRow)
    {
        movedEntity = getEntities(*lastChunk)[lastRow];
        getEntities(*location.chunk)[location.row] = movedEntity;

        for (UInt32 column = 0u; column < getColumnCount(); ++column)
        {
            const UInt32 size = m_columns[column].size;
            UInt8* const destination = static_cast<UInt8*>(getColumnData(*location.chunk, column));
            const UInt8* const source = static_cast<const UInt8*>(getColumnData(*lastChunk, column));
            gp::memory::copyMemory(destination + location.row * size, source + lastRow * size, size);
            location.chunk->markColumnWritten(column, version);
        }
    }

    --lastChunk->count;
    --m_entityCount;
    if (lastChunk->count == 0u)
    {
        m_allocator->free(lastChunk);
        m_chunks.popBack();
    }

    return movedEntity;
}

UInt32 Archetype::findColumn(const ComponentId componentId) const noexcept
{
    if (componentId >= kMaxComponents)
    {
        return kInvalidColumn;
    }
    const UInt8 column = m_columnByComponent[componentId];
    return column == kNoColumn ? kInvalidColumn : column;
}

ArchetypeEdge& Archetype::getEdge(const ComponentId componentId) noexcept
{
    return m_edges.findOrAdd(componentId);
}

Entity* Archetype::getEntities(Chunk& chunk) const noexcept
{
    return reinterpret_cast<Entity*>(chunk.getBytes() + kChunkHeaderSizeBytes);
}

const Entity* Archetype::getEntities(const Chunk& chunk) const noexcept
{
    return reinterpret_cast<const Entity*>(chunk.getBytes() + kChunkHeaderSizeBytes);
}

void* Archetype::getColumnData(Chunk& chunk, const UInt32 columnIndex) const noexcept
{
    return chunk.getBytes() + m_columns[columnIndex].offset;
}

const void* Archetype::getColumnData(const Chunk& chunk, const UInt32 columnIndex) const noexcept
{
    return chunk.getBytes() + m_columns[columnIndex].offset;
}

ArchetypeId Archetype::getId() const noexcept
{
    return m_id;
}

const ComponentSet& Archetype::getSignature() const noexcept
{
    return m_signature;
}

const gp::Vector<ArchetypeColumn>& Archetype::getColumns() const noexcept
{
    return m_columns;
}

UInt32 Archetype::getColumnCount() const noexcept
{
    return static_cast<UInt32>(m_columns.size());
}

UInt32 Archetype::getChunkCapacity() const noexcept
{
    return m_chunkCapacity;
}

const gp::Vector<Chunk*>& Archetype::getChunks() const noexcept
{
    return m_chunks;
}

UInt32 Archetype::getEntityCount() const noexcept
{
    return m_entityCount;
}

}   // namespace gp::ecs
