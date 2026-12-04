// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentSet.hpp"
#include "containers/arrays/Array.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "CoreMinimal.hpp"
#include "Ecs.hpp"
#include "EcsTypes.hpp"
#include "storage/Chunk.hpp"

namespace gp::ecs
{

class ChunkAllocator;
class ComponentRegistry;

/// @brief Location of one entity's row: a chunk of its archetype plus the row inside it.
struct ChunkRow
{
    Chunk* chunk{ nullptr };   //<! Chunk holding the row; `nullptr` means "no row".
    UInt32 row{ 0u };          //<! Row index in `[0, chunk->count)`.
};

/// @brief Per-archetype description of one component column: which component, how big, where it starts.
struct ArchetypeColumn
{
    ComponentId componentId{ kInvalidComponentId };   //<! Component stored in the column.
    UInt32 size{ 0u };                                //<! Bytes per row.
    UInt32 offset{ 0u };                              //<! Byte offset from the chunk base; a multiple of 64.
};

/// @brief Cached neighbors of an archetype in the archetype graph, for one component.
struct ArchetypeEdge
{
    Archetype* add{ nullptr };      //<! Archetype reached by adding the component; `nullptr` until first used.
    Archetype* remove{ nullptr };   //<! Archetype reached by removing the component; `nullptr` until first used.
};

/// @brief Storage for every entity that has exactly one set of components (its signature).
/// @details The archetype owns a list of 16 KiB chunks. All chunks share one layout, computed once here: the capacity
///          and the offset of each column. Rows are kept dense across the whole archetype: every chunk is full except
///          the last one. `addRow` appends to the last chunk; `removeRow` fills the hole with the archetype's very last
///          row, so iteration never meets a sparse chunk and the trailing chunk is freed as soon as it empties.
///          Columns are ordered by ascending `ComponentId`, the order `ComponentSet` iterates its bits in, and a
///          256-byte table maps any `ComponentId` to its column in O(1) for `World::get` and `ChunkView` lookups.
/// @note Not thread-safe. Structural changes run on one thread; reading or writing component values in existing
///       rows from parallel jobs is safe as long as jobs touch disjoint chunks.
class GP_ECS_API Archetype final
{
public:
    /// @brief Sentinel returned by `findColumn` for a component the archetype does not have.
    static constexpr UInt32 kInvalidColumn = 0xFFFFFFFFu;

private:
    /// @brief Entry of `m_columnByComponent` for a component the archetype does not have.
    static constexpr UInt8 kNoColumn = 0xFFu;

    static_assert(kMaxComponentsPerArchetype < kNoColumn, "Column indices must fit in the lookup table.");

public:
    /// @brief Builds the archetype layout for a signature; no chunk is allocated until the first `addRow`.
    /// @param[in] id Id of the archetype inside its world.
    /// @param[in] signature Components every row has; every id must be registered in `registry` and there must be at
    ///            most `kMaxComponentsPerArchetype` of them.
    /// @param[in] registry Registry that resolves component sizes.
    /// @param[in] allocator Chunk source; must outlive the archetype.
    Archetype(
        const ArchetypeId id,
        const ComponentSet& signature,
        const ComponentRegistry& registry,
        ChunkAllocator& allocator
    ) noexcept;

    /// @brief Copying and moving are disabled; chunks point back to their archetype.
    Archetype(const Archetype&) = delete;
    Archetype& operator=(const Archetype&) = delete;
    Archetype(Archetype&&) = delete;
    Archetype& operator=(Archetype&&) = delete;

    /// @brief Returns every chunk to the allocator.
    ~Archetype() noexcept;

    /// @brief Appends a row for `entity`.
    /// @details The entity column is filled; component columns of the new row are left uninitialized, so the caller
    ///          must write every one of them. All columns of the receiving chunk are stamped with `version`.
    /// @param[in] entity Entity stored in the row.
    /// @param[in] version Current world version.
    /// @return Location of the new row, or one with `chunk == nullptr` if a chunk could not be allocated.
    [[nodiscard]] ChunkRow addRow(const Entity entity, const ChangeVersion version) noexcept;

    /// @brief Removes a row by moving the archetype's last row into it (swap-back).
    /// @details Component data is copied with `memcpy`, so no constructor or destructor runs. When a row moves, all
    ///          columns of the receiving chunk are stamped with `version`. The last chunk is freed once empty.
    /// @param[in] location A live row of this archetype.
    /// @param[in] version Current world version.
    /// @return The entity that now occupies `location` and whose record the caller must update, or an invalid entity
    ///         if the removed row was the last one and nothing moved.
    [[nodiscard]] Entity removeRow(const ChunkRow location, const ChangeVersion version) noexcept;

    /// @brief Finds the column storing a component.
    /// @param[in] componentId Registered component id.
    /// @return Column index in `[0, getColumnCount())`, or `kInvalidColumn` if the signature lacks the component.
    [[nodiscard]] UInt32 findColumn(const ComponentId componentId) const noexcept;

    /// @brief Returns the cached add/remove transitions for a component, creating an empty entry on first use.
    /// @details Filled by `World` the first time an entity of this archetype gains or loses the component, so later
    ///          transitions skip the signature lookup.
    /// @param[in] componentId Component being added or removed.
    /// @return Mutable edge entry.
    [[nodiscard]] ArchetypeEdge& getEdge(const ComponentId componentId) noexcept;

    /// @brief Returns the entity column of a chunk.
    /// @param[in] chunk A chunk of this archetype.
    /// @return Pointer to `chunk.count` packed entities.
    [[nodiscard]] Entity* getEntities(Chunk& chunk) const noexcept;

    /// @copydoc Archetype::getEntities(Chunk&) const
    [[nodiscard]] const Entity* getEntities(const Chunk& chunk) const noexcept;

    /// @brief Returns the start of a component column inside a chunk.
    /// @param[in] chunk A chunk of this archetype.
    /// @param[in] columnIndex Column in `[0, getColumnCount())`.
    /// @return Pointer to `chunk.count` packed values, 64-byte aligned.
    [[nodiscard]] void* getColumnData(Chunk& chunk, const UInt32 columnIndex) const noexcept;

    /// @copydoc Archetype::getColumnData(Chunk&, const UInt32) const
    [[nodiscard]] const void* getColumnData(const Chunk& chunk, const UInt32 columnIndex) const noexcept;

    /// @brief Returns the id of the archetype inside its world.
    /// @return Archetype id.
    [[nodiscard]] ArchetypeId getId() const noexcept;

    /// @brief Returns the components every row has.
    /// @return Signature bitset.
    [[nodiscard]] const ComponentSet& getSignature() const noexcept;

    /// @brief Returns the layout of each component column, ordered by ascending `ComponentId`.
    /// @return Column descriptions.
    [[nodiscard]] const gp::Vector<ArchetypeColumn>& getColumns() const noexcept;

    /// @brief Returns the number of component columns.
    /// @return Column count in `[0, kMaxComponentsPerArchetype]`.
    [[nodiscard]] UInt32 getColumnCount() const noexcept;

    /// @brief Returns the number of rows one chunk holds.
    /// @return Rows per chunk, at least 1.
    [[nodiscard]] UInt32 getChunkCapacity() const noexcept;

    /// @brief Returns the chunks, all full except possibly the last.
    /// @return Chunk list.
    [[nodiscard]] const gp::Vector<Chunk*>& getChunks() const noexcept;

    /// @brief Returns the total number of rows across all chunks.
    /// @return Entity count.
    [[nodiscard]] UInt32 getEntityCount() const noexcept;

private:
    gp::Vector<ArchetypeColumn> m_columns;
    gp::Vector<Chunk*> m_chunks;
    gp::Map<ComponentId, ArchetypeEdge> m_edges;
    gp::Array<UInt8, kMaxComponents> m_columnByComponent;   //<! `ComponentId` -> column, `kNoColumn` if absent.
    ComponentSet m_signature;
    ChunkAllocator* m_allocator{ nullptr };
    ArchetypeId m_id{ kInvalidArchetypeId };
    UInt32 m_chunkCapacity{ 0u };
    UInt32 m_entityCount{ 0u };
};

}   // namespace gp::ecs
