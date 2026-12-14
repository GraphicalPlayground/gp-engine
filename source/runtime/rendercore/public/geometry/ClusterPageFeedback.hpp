// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief One page request DAG traversal appends to a GPU feedback ring slot (8 bytes).
/// @details Traversal requests every page of a wanted child group, resident or not (`PageRequests.hlsli`): a resident
///          page is refreshed in the LRU, a missing one is fetched. Mirrors `PageFeedbackEntry` in
///          `/Engine/RenderCore/geometry/ClusterPageFeedback.hlsli`.
struct PageFeedbackEntry
{
public:
    UInt32 virtualPageId{ kInvalidVirtualPageId };   ///< Requested virtual page ID.
    UInt32 priority{ 0u };   ///< Higher = more urgent. GPU: `projectedError / threshold` in 24.8 fixed point.
};

/// @brief Header at byte offset 0 of each GPU feedback ring slot (16 bytes).
/// @details A slot is `[header][PageFeedbackEntry x capacity][UInt32 x dedupMaskWordCount]`. The trailing bitmask holds
///          one bit per virtual page: the first GPU lane to set a page's bit appends the entry, the rest only count a
///          dedup hit. The CPU zeroes the header counters and the mask when it recycles the slot. Mirrors
///          `PageFeedbackHeader` in `/Engine/RenderCore/geometry/ClusterPageFeedback.hlsli`.
struct PageFeedbackHeader
{
public:
    UInt32 requestCount{ 0u };         ///< Atomic append cursor (may run past `capacity`).
    UInt32 capacity{ 0u };             ///< Maximum `PageFeedbackEntry` records that fit in this slot.
    UInt32 droppedCount{ 0u };         ///< Requests dropped because `requestCount >= capacity`.
    UInt32 dedupMaskWordCount{ 0u };   ///< 32-bit words in the dedup bitmask that follows the entries.
};

static_assert(sizeof(PageFeedbackEntry) == 8u, "PageFeedbackEntry must match ClusterPageFeedback.hlsli.");
static_assert(offsetof(PageFeedbackEntry, priority) == 4u);
static_assert(sizeof(PageFeedbackHeader) == 16u, "PageFeedbackHeader must match ClusterPageFeedback.hlsli.");
static_assert(offsetof(PageFeedbackHeader, dedupMaskWordCount) == 12u);
static_assert(std::is_trivially_copyable_v<PageFeedbackEntry>);
static_assert(std::is_trivially_copyable_v<PageFeedbackHeader>);

/// @brief Returns how many 32-bit dedup mask words cover `maxVirtualPages` virtual page IDs (one bit each).
/// @param[in] maxVirtualPages Residency table capacity of the page pool.
/// @return `ceil(maxVirtualPages / 32)`.
[[nodiscard]] constexpr UInt32 getPageFeedbackDedupMaskWordCount(const UInt32 maxVirtualPages) noexcept
{
    return (maxVirtualPages + 31u) / 32u;
}

/// @brief Returns the byte offset of the dedup bitmask in a feedback ring slot (right after the entries).
/// @param[in] capacity `PageFeedbackHeader::capacity` of the slot.
/// @return `sizeof(PageFeedbackHeader) + capacity * sizeof(PageFeedbackEntry)`.
[[nodiscard]] constexpr UInt32 getPageFeedbackDedupMaskByteOffset(const UInt32 capacity) noexcept
{
    return static_cast<UInt32>(sizeof(PageFeedbackHeader)) + capacity * static_cast<UInt32>(sizeof(PageFeedbackEntry));
}

/// @brief Returns the total byte size of one feedback ring slot (header, entries, dedup bitmask).
/// @param[in] capacity Entries per slot.
/// @param[in] dedupMaskWordCount Dedup bitmask words per slot.
/// @return Slot size in bytes.
[[nodiscard]] constexpr UInt32 getPageFeedbackSlotBytes(const UInt32 capacity, const UInt32 dedupMaskWordCount) noexcept
{
    return getPageFeedbackDedupMaskByteOffset(capacity) + dedupMaskWordCount * static_cast<UInt32>(sizeof(UInt32));
}

}   // namespace gp::rendercore
