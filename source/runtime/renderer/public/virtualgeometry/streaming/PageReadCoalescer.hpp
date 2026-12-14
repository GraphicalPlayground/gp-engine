// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief One streaming page scheduled for ranged disk I/O and optional zstd decompression.
struct PageReadItem
{
public:
    UInt32 virtualPageId{ rendercore::kInvalidVirtualPageId };   ///< Target virtual page ID in `GeometryPagePool`.
    UInt32 meshId{ 0u };                                         ///< Streamed mesh ID (groups pages from one file).
    UInt32 localPageIndex{ 0u };                                 ///< Logical page index within the mesh.
    UInt32 priority{ 0u };                                       ///< Request priority from GPU feedback.
    UInt64 fileOffset{ 0u };                                     ///< Absolute byte offset inside the cooked file.
    UInt32 storedSize{ 0u };                                     ///< Stored byte size on disk (compressed or raw).
    UInt32 rawSize{ 0u };                                        ///< Uncompressed `ClusterPage` byte size.
    bool isCompressed{ false };                                  ///< True when stored bytes are a zstd frame.
};

/// @brief Coalescing limits for merging adjacent page reads into one ranged I/O operation.
struct PageReadCoalesceSettings
{
public:
    /// @brief Maximum byte gap between two consecutive pages to still merge them (`0` = strictly adjacent only).
    UInt64 maxGapBytes{ 0u };
    /// @brief Maximum combined byte span of a single coalesced ranged read (default 512 KiB).
    UInt64 maxBatchBytes{ 512u * 1024u };
    /// @brief Maximum number of pages merged into one ranged read.
    UInt32 maxPagesPerBatch{ 16u };
};

/// @brief One ranged disk read covering `[firstItem, firstItem + itemCount)` in the sorted `PageReadItem` list.
struct CoalescedPageRead
{
public:
    UInt32 meshId{ 0u };        ///< Owning streamed mesh ID.
    UInt32 maxPriority{ 0u };   ///< Highest priority among the coalesced pages.
    UInt64 fileOffset{ 0u };    ///< Start byte offset of the combined ranged read.
    UInt64 totalBytes{ 0u };    ///< Total bytes to read from `fileOffset`.
    UInt32 firstItem{ 0u };     ///< First index into the sorted `PageReadItem` array.
    UInt32 itemCount{ 0u };     ///< Number of contiguous items covered by this read.
};

/// @brief Sorts `inOutItems` by `(meshId, fileOffset)` and coalesces adjacent reads from the same mesh.
/// @details Merging adjacent compressed pages into one ranged read cuts OS seek/syscall overhead while reading zero
///          wasted bytes when `settings.maxGapBytes == 0`. Output batches are ordered by descending `maxPriority` so
///          urgent pages are submitted first.
/// @param[in,out] inOutItems Page reads to sort in place; output batches index into this array.
/// @param[in] settings Coalescing gap, byte-span, and page-count limits.
/// @param[out] outBatches Receives the coalesced ranged reads in descending priority order.
GP_RENDERER_API void coalescePageReads(
    gp::Vector<PageReadItem>& inOutItems,
    const PageReadCoalesceSettings& settings,
    gp::Vector<CoalescedPageRead>& outBatches
) noexcept;

}   // namespace gp::renderer
