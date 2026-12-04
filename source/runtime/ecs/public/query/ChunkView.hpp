// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "component/ComponentRegistry.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "EcsTypes.hpp"
#include "storage/Archetype.hpp"
#include "storage/Chunk.hpp"

namespace gp::ecs
{

/// @brief Typed access to the columns of one chunk visited by a query.
/// @details Every view returned covers the same `getCount()` rows in the same order, so row `i` of `read<A>()` and
///          row `i` of `write<B>()` belong to the same entity, `getEntities()[i]`.
/// @note Two jobs may hold views of different chunks at once; a chunk must not be shared between jobs.
class ChunkView
{
public:
    /// @brief Builds a view; done by `Query`.
    /// @param[in] registry Registry resolving component types to ids.
    /// @param[in] archetype Archetype owning the chunk.
    /// @param[in] chunk Chunk to expose.
    /// @param[in] writeVersion Version stamped by `write()`.
    ChunkView(
        const ComponentRegistry& registry, const Archetype& archetype, Chunk& chunk, const ChangeVersion writeVersion
    ) noexcept
        : m_registry(&registry)
        , m_archetype(&archetype)
        , m_chunk(&chunk)
        , m_writeVersion(writeVersion)
    {}

    /// @brief Returns the number of rows in the chunk.
    /// @return Row count, at least 1.
    [[nodiscard]] UInt32 getCount() const noexcept
    {
        return m_chunk->count;
    }

    /// @brief Returns the entity of each row.
    /// @return Read-only view of `getCount()` entities.
    [[nodiscard]] gp::ConstVectorView<Entity> getEntities() const noexcept
    {
        return gp::ConstVectorView<Entity>(m_archetype->getEntities(*m_chunk), m_chunk->count);
    }

    /// @brief Checks whether the chunk stores `T` (useful for optional components).
    /// @tparam T Component type.
    /// @return True if the archetype has `T`.
    template <IsComponent T>
    [[nodiscard]] bool has() const noexcept
    {
        return findColumn<T>() != Archetype::kInvalidColumn;
    }

    /// @brief Reads a column without marking it changed.
    /// @tparam T Component type the archetype has.
    /// @return Read-only view of `getCount()` values.
    template <IsComponent T>
    [[nodiscard]] gp::ConstVectorView<T> read() const noexcept
    {
        const UInt32 column = findColumn<T>();
        GP_ASSERT(column != Archetype::kInvalidColumn, "Chunk does not store this component.");
        return gp::ConstVectorView<T>(
            static_cast<const T*>(m_archetype->getColumnData(*m_chunk, column)), m_chunk->count
        );
    }

    /// @brief Gives write access to a column and stamps it with the current world version.
    /// @tparam T Component type the archetype has.
    /// @return Mutable view of `getCount()` values.
    template <IsComponent T>
    [[nodiscard]] gp::VectorView<T> write() noexcept
    {
        const UInt32 column = findColumn<T>();
        GP_ASSERT(column != Archetype::kInvalidColumn, "Chunk does not store this component.");
        m_chunk->markColumnWritten(column, m_writeVersion);
        return gp::VectorView<T>(static_cast<T*>(m_archetype->getColumnData(*m_chunk, column)), m_chunk->count);
    }

    /// @brief Returns the last version that wrote a column.
    /// @tparam T Component type the archetype has.
    /// @return Column change version.
    template <IsComponent T>
    [[nodiscard]] ChangeVersion getColumnVersion() const noexcept
    {
        const UInt32 column = findColumn<T>();
        GP_ASSERT(column != Archetype::kInvalidColumn, "Chunk does not store this component.");
        return m_chunk->columnVersions[column];
    }

private:
    template <IsComponent T>
    [[nodiscard]] UInt32 findColumn() const noexcept
    {
        return m_archetype->findColumn(m_registry->find<T>());
    }

private:
    const ComponentRegistry* m_registry{ nullptr };
    const Archetype* m_archetype{ nullptr };
    Chunk* m_chunk{ nullptr };
    ChangeVersion m_writeVersion{ 0u };
};

}   // namespace gp::ecs
