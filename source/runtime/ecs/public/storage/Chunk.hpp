// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "EcsTypes.hpp"
#include "memory/MemoryBase.hpp"

namespace gp::ecs
{

class Archetype;

/// @brief Header of a 16 KiB archetype chunk; the SoA columns follow it in the same block.
/// @details Layout of one block, each column starting on a 64-byte boundary:
///          @code
///          [ Chunk header ][ Entity[capacity] ][ T0[capacity] ][ T1[capacity] ] ... up to kChunkSizeBytes
///          @endcode
///          Column offsets and the capacity are identical for every chunk of an archetype, so they live in the
///          `Archetype`, not here. The header only holds what differs per chunk: the row count and one change version
///          per component column.
/// @note Constructed in place by `Archetype` at the start of a block from `ChunkAllocator`.
struct Chunk
{
public:
    Archetype* archetype{ nullptr };                              //<! Owner; every row has its signature.
    UInt32 count{ 0u };                                           //<! Live rows, packed in `[0, count)`.
    ChangeVersion columnVersions[kMaxComponentsPerArchetype]{};   //<! Last world version that wrote each column.

public:
    /// @brief Returns the first byte of the block, where the header starts and column offsets are measured from.
    /// @return Base address of the chunk block.
    [[nodiscard]] UInt8* getBytes() noexcept
    {
        return reinterpret_cast<UInt8*>(this);
    }

    /// @copydoc Chunk::getBytes()
    [[nodiscard]] const UInt8* getBytes() const noexcept
    {
        return reinterpret_cast<const UInt8*>(this);
    }

    /// @brief Stamps a column as written at `version`.
    /// @details Versions only move forward (wrap-safe, see `isVersionNewer`), so an older stamp never hides a newer
    ///          write.
    /// @param[in] columnIndex Column of the owning archetype, in `[0, getColumnCount())`.
    /// @param[in] version Current world version.
    void markColumnWritten(const UInt32 columnIndex, const ChangeVersion version) noexcept
    {
        if (isVersionNewer(version, columnVersions[columnIndex]))
        {
            columnVersions[columnIndex] = version;
        }
    }
};

/// @brief Bytes reserved for the chunk header; the entity column starts right after.
inline constexpr UInt32 kChunkHeaderSizeBytes =
    static_cast<UInt32>(gp::memory::align(sizeof(Chunk), kComponentColumnAlignment));

}   // namespace gp::ecs
