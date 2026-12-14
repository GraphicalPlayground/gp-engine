// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Sentinel physical slot index: the virtual page is not resident in the GPU page pool.
inline constexpr UInt32 kInvalidPhysicalPageSlot = 0xFFFFFFFFu;

/// @brief Sentinel virtual page ID: unallocated or invalid page table entry.
inline constexpr UInt32 kInvalidVirtualPageId = 0xFFFFFFFFu;

/// @brief Bitmask flags of `PageResidencyEntry::flags` (`GP_PAGE_RESIDENCY_*` in `RenderCoreLayouts.hlsli`).
enum class PageResidencyFlags : UInt32
{
    None = 0u,                  ///< Not resident.
    Resident = 1u << 0u,        ///< Physical page slot is allocated and valid for GPU reads.
    Pinned = 1u << 1u,          ///< Root page pinned in VRAM (immune to LRU eviction).
    PendingUpload = 1u << 2u,   ///< Slot reserved while async transfer upload is still in flight.
};

/// @brief One entry of the GPU page residency table (16 bytes, one `uint4` load per virtual page).
/// @details Indexed by `virtualPageId`. When `Resident` is set, `byteOffset` points into the page pool byte-address
///          buffer (`physicalSlot * pageSlotBytes`). When clear, `physicalSlot` is `kInvalidPhysicalPageSlot`, so DAG
///          traversal falls back to the resident parent LOD and requests the page. Mirrors `PageResidencyEntry` in
///          `/Engine/RenderCore/RenderCoreLayouts.hlsli`.
struct PageResidencyEntry
{
public:
    UInt32 physicalSlot{ kInvalidPhysicalPageSlot };   ///< Physical slot `[0 .. maxPhysicalPages - 1]`, or invalid.
    UInt32 byteOffset{ 0u };                           ///< Byte offset in the page pool buffer.
    UInt32 byteSize{ 0u };                             ///< Valid payload bytes written into the slot.
    PageResidencyFlags flags{ PageResidencyFlags::None };   ///< `Resident` / `Pinned` / `PendingUpload` bitmask.
};

static_assert(sizeof(PageResidencyEntry) == 16u, "PageResidencyEntry must match RenderCoreLayouts.hlsli.");
static_assert(offsetof(PageResidencyEntry, physicalSlot) == 0u);
static_assert(offsetof(PageResidencyEntry, byteOffset) == 4u);
static_assert(offsetof(PageResidencyEntry, byteSize) == 8u);
static_assert(offsetof(PageResidencyEntry, flags) == 12u);
static_assert(std::is_trivially_copyable_v<PageResidencyEntry>);

}   // namespace gp::rendercore

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rendercore::PageResidencyFlags);
