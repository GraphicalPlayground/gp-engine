// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/ResourceForward.hpp"          // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterPage.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // `BufferRef` needs the complete type.
#include "templates/Enums.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::renderer
{

/// @brief Sentinel physical slot index indicating a virtual page is not resident in the GPU page pool.
inline constexpr UInt32 kInvalidPhysicalPageSlot = 0xFFFFFFFFu;

/// @brief Sentinel virtual page ID indicating an unallocated or invalid page table entry.
inline constexpr UInt32 kInvalidVirtualPageId = 0xFFFFFFFFu;

/// @brief Minimum configurable fixed slot size for `GeometryPagePool` (4 KiB; production uses 64-128 KiB).
inline constexpr UInt32 kMinPagePoolSlotBytes = 4u * 1024u;

/// @brief Bitmask flags for `PageResidencyEntry::flags`.
enum class PageResidencyFlags : UInt32
{
    None = 0u,                  ///< Not resident.
    Resident = 1u << 0u,        ///< Physical page slot is allocated and valid for GPU reads.
    Pinned = 1u << 1u,          ///< Root page pinned in VRAM (immune to LRU eviction).
    PendingUpload = 1u << 2u,   ///< Slot reserved while async transfer upload is still in flight.
};

/// @brief Unique logical identifier for one page of a virtualized mesh (`meshId`, `localPageIndex`).
struct PageKey
{
public:
    UInt32 meshId{ 0u };           ///< Owning mesh handle/slot ID.
    UInt32 localPageIndex{ 0u };   ///< Logical page index within the mesh (`0` = always-resident root page).

    [[nodiscard]] constexpr bool operator==(const PageKey& other) const noexcept = default;
};

/// @brief One entry of the GPU Page Residency Table (`16` bytes, one `uint4` load per virtual page).
/// @details Indexed by `virtualPageId`. When `Resident` is set, `byteOffset` points directly into the
/// `GeometryPagePool`
///          GPU byte-address buffer (`physicalSlot * pageSlotBytes`). When clear, `physicalSlot` is
///          `kInvalidPhysicalPageSlot` so GPU DAG traversal falls back to the resident parent LOD and records a
///          streaming feedback request (`RND-1203`).
struct PageResidencyEntry
{
public:
    UInt32 physicalSlot{ kInvalidPhysicalPageSlot };   ///< Physical slot `[0 .. maxPhysicalPages - 1]`, or invalid.
    UInt32 byteOffset{ 0u };   ///< Byte offset in `PagePool` buffer (`physicalSlot * slotBytes`).
    UInt32 byteSize{ 0u };     ///< Valid payload bytes written into the slot (`<= slotBytes`).
    PageResidencyFlags flags{ PageResidencyFlags::None };   ///< `Resident` / `Pinned` / `PendingUpload` bitmask.
};

/// @brief Virtual page range allocated for a mesh in the `GeometryPagePool` residency table.
struct VirtualPageRange
{
public:
    UInt32 baseVirtualPageId{ kInvalidVirtualPageId };   ///< First virtual page ID in the residency table.
    UInt32 pageCount{ 0u };                              ///< Number of contiguous virtual pages registered.
    memory::OffsetAllocation allocation{};   ///< Internal `OffsetAllocator` handle for `unregisterMeshPages`.

    /// @brief Returns true when this range holds live virtual page table entries.
    [[nodiscard]] bool isValid() const noexcept
    {
        return allocation.isValid() && pageCount > 0u;
    }
};

/// @brief Record describing a streaming page evicted by LRU under VRAM pressure.
struct PageEvictionRecord
{
public:
    UInt32 virtualPageId{ kInvalidVirtualPageId };     ///< Evicted virtual page ID (now marked non-resident).
    UInt32 physicalSlot{ kInvalidPhysicalPageSlot };   ///< Physical slot reclaimed and reassigned.
    PageKey key{};                                     ///< Logical `(meshId, localPageIndex)` of the evicted page.
};

/// @brief Creation parameters for `GeometryPagePool`.
struct PagePoolDesc
{
public:
    /// @brief Fixed byte size of every physical slot (`[4 KiB, 128 KiB]`, default `128 KiB`).
    UInt32 pageSlotBytes{ rendercore::kClusterPageMaxBytes };

    /// @brief Total physical page slots in VRAM (e.g. `512 * 128 KiB = 64 MiB`).
    UInt32 maxPhysicalPages{ 512u };

    /// @brief Total virtual page entries in the GPU Page Residency Table across all registered meshes.
    UInt32 maxVirtualPages{ 16384u };

    /// @brief Maximum concurrent registered virtual meshes (`OffsetAllocator` node budget).
    UInt32 maxMeshRegistrations{ 4096u };
};

/// @brief Runtime telemetry snapshot for `GeometryPagePool`.
struct PagePoolStats
{
public:
    UInt32 pageSlotBytes{ 0u };            ///< Fixed byte stride per physical page slot.
    UInt32 maxPhysicalPages{ 0u };         ///< Total physical slots in the pool.
    UInt32 usedPhysicalPages{ 0u };        ///< Currently occupied physical slots (pinned + streaming).
    UInt32 pinnedPhysicalPages{ 0u };      ///< Currently pinned root page slots (never evicted by LRU).
    UInt32 freePhysicalPages{ 0u };        ///< Unoccupied physical slots available without eviction.
    UInt32 maxVirtualPages{ 0u };          ///< Total residency table capacity.
    UInt32 registeredVirtualPages{ 0u };   ///< Virtual pages currently registered by live meshes.
    UInt32 evictionCount{ 0u };            ///< Cumulative LRU evictions since pool creation.
    UInt64 totalVramBytes{ 0u };           ///< Total GPU page pool buffer size in bytes.
    UInt64 usedVramBytes{ 0u };            ///< Bytes occupied by currently resident pages.
};

/// @brief GPU Geometry Page Pool (fixed-slot 64-128 KiB allocator + O(1) LRU eviction) and GPU Page Residency Table
///        (`RND-1202`), separate from static `GeometryPool`.
/// @details Owns two device-local GPU buffers (both BDA-enabled when supported):
///          1. `PageBuffer`: `maxPhysicalPages * pageSlotBytes` byte-address buffer holding self-contained
///             `rendercore::ClusterPage` binary payloads at fixed `slot * pageSlotBytes` offsets.
///          2. `ResidencyBuffer`: `PageResidencyEntry[maxVirtualPages]` structured buffer mapping each logical
///             `virtualPageId` to its resident physical slot and byte offset (or `kInvalidPhysicalPageSlot`).
///
///          Allocation, touch, free, and LRU eviction all run in O(1) via an intrusive doubly-linked list over
///          non-pinned streaming slots. Pinned root pages (`Pinned`) are excluded from the LRU list and can never be
///          evicted under VRAM pressure.
/// @note Not thread-safe: owned and driven by the render thread.
class GP_RENDERER_API GeometryPagePool final
{
public:
    /// @brief Allocates the fixed-slot GPU page buffer, GPU residency table buffer, and CPU LRU structures.
    /// @param[in] desc Pool capacities and fixed slot byte size.
    explicit GeometryPagePool(const PagePoolDesc& desc = {}) noexcept;

    /// @brief Releases GPU buffers and CPU tracking tables.
    ~GeometryPagePool() noexcept;

    GeometryPagePool(const GeometryPagePool&) = delete;
    GeometryPagePool& operator=(const GeometryPagePool&) = delete;
    GeometryPagePool(GeometryPagePool&&) = delete;
    GeometryPagePool& operator=(GeometryPagePool&&) = delete;

    /// @brief Returns true if the GPU page buffer and residency table were created cleanly.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Registers a contiguous range of `pageCount` virtual pages for a mesh in the residency table.
    /// @param[in] pageCount Number of logical pages in the mesh (`>= 1`).
    /// @param[out] outRange Receives the allocated virtual page range (`baseVirtualPageId`, `pageCount`).
    /// @return True on success, or false if the residency table is exhausted or `pageCount == 0`.
    [[nodiscard]] bool registerMeshPages(UInt32 pageCount, VirtualPageRange& outRange) noexcept;

    /// @brief Unregisters a mesh's virtual page range, reclaiming all resident physical slots (including pinned roots)
    ///        and clearing their residency entries.
    /// @param[in,out] range Range returned by `registerMeshPages`; invalidated on return.
    void unregisterMeshPages(VirtualPageRange& range) noexcept;

    /// @brief Allocates (or reuses if already resident) a physical slot for `virtualPageId`.
    /// @details If the pool is full, evicts the least-recently-used non-pinned streaming slot in O(1), marks the
    ///          evicted virtual page non-resident in the residency table, and optionally reports it via `outEvicted`.
    ///          Returns false without modifying any slot if every physical slot is pinned, or if the least recently
    ///          used page was used at `frameIndex` (touched or allocated this frame): pages on the current cut are
    ///          never evicted to make room for new ones.
    /// @param[in] virtualPageId Target virtual page ID (`< maxVirtualPages`).
    /// @param[in] key Logical `(meshId, localPageIndex)` identifier stored on the slot.
    /// @param[in] pinned True for always-resident root pages (excluded from LRU eviction).
    /// @param[in] frameIndex Current render frame index for LRU recency tracking.
    /// @param[out] outPhysicalSlot Receives the assigned physical slot `[0 .. maxPhysicalPages - 1]`.
    /// @param[out] outEvicted Optional output populated if an LRU eviction occurred (`virtualPageId != invalid`).
    /// @return True on success, or false if `virtualPageId` is invalid, all physical slots are pinned, or every
    ///         evictable page was used this frame.
    [[nodiscard]] bool allocatePage(
        UInt32 virtualPageId,
        PageKey key,
        bool pinned,
        UInt64 frameIndex,
        UInt32& outPhysicalSlot,
        PageEvictionRecord* outEvicted = nullptr
    ) noexcept;

    /// @brief Marks a resident streaming page as most-recently-used (O(1) LRU promotion). No-op if not resident or
    ///        pinned.
    /// @param[in] virtualPageId Virtual page ID to promote.
    /// @param[in] frameIndex Current render frame index.
    void touchPage(UInt32 virtualPageId, UInt64 frameIndex) noexcept;

    /// @brief Marks an allocated slot as `PendingUpload` (clearing `Resident`) while an async `GpuUploader` transfer is
    ///        in flight, preventing GPU traversal from reading uninitialized slot memory.
    /// @param[in] virtualPageId Virtual page ID whose physical slot was just allocated.
    void markPagePendingUpload(UInt32 virtualPageId) noexcept;

    /// @brief Finalizes an in-flight upload once `GpuUploader` retires: sets `Resident`, clears `PendingUpload`,
    /// records
    ///        `byteSize`, and marks the residency table dirty for GPU sync.
    /// @param[in] virtualPageId Virtual page ID whose transfer retired.
    /// @param[in] byteSize Valid payload size written into the physical slot.
    void markPageUploadComplete(UInt32 virtualPageId, UInt32 byteSize) noexcept;

    /// @brief Records one more allocated page that depends on `virtualPageId` (a child page whose parent clusters it
    ///        holds), removing it from the LRU list so it cannot be evicted while the dependent is in the pool.
    /// @note No-op if `virtualPageId` holds no slot. Counts are cleared when the slot is freed or reassigned.
    /// @param[in] virtualPageId Dependency page (resident or pending upload).
    void addResidentDependent(UInt32 virtualPageId) noexcept;

    /// @brief Releases one dependent recorded by `addResidentDependent`; at zero the page re-enters the LRU list.
    /// @param[in] virtualPageId Dependency page.
    void removeResidentDependent(UInt32 virtualPageId) noexcept;

    /// @brief Returns how many allocated pages currently depend on `virtualPageId` (0 if it holds no slot).
    /// @param[in] virtualPageId Page to query.
    /// @return Number of dependents pinning the page against eviction.
    [[nodiscard]] UInt32 getResidentDependentCount(UInt32 virtualPageId) const noexcept;

    /// @brief Releases the physical slot held by `virtualPageId` (if resident) and marks it non-resident.
    /// @param[in] virtualPageId Virtual page ID to evict/free.
    void freePage(UInt32 virtualPageId) noexcept;

    /// @brief Writes a `ClusterPage` binary payload into `physicalSlot` in the GPU page buffer.
    /// @param[in] physicalSlot Physical slot returned by `allocatePage`.
    /// @param[in] bytes Self-contained page bytes (`bytes.size() <= pageSlotBytes`).
    /// @return True on success, or false if `physicalSlot` is invalid or `bytes` exceeds `pageSlotBytes`.
    [[nodiscard]] bool writePageData(UInt32 physicalSlot, gp::ConstVectorView<UInt8> bytes) noexcept;

    /// @brief Uploads dirty CPU residency table entries to the GPU `ResidencyBuffer`.
    /// @return True if the GPU residency buffer is up to date (no-op when clean).
    [[nodiscard]] bool syncResidencyTableToGpu() noexcept;

    /// @brief Returns the GPU byte-address page pool buffer (`maxPhysicalPages * pageSlotBytes`).
    [[nodiscard]] rhi::resource::Buffer* getPageBuffer() const noexcept;

    /// @brief Returns the 64-bit GPU Buffer Device Address (BDA) of `PageBuffer` (`0` if unsupported).
    [[nodiscard]] UInt64 getPageBufferDeviceAddress() const noexcept;

    /// @brief Returns the GPU structured residency table buffer (`PageResidencyEntry[maxVirtualPages]`).
    [[nodiscard]] rhi::resource::Buffer* getResidencyBuffer() const noexcept;

    /// @brief Returns the 64-bit GPU Buffer Device Address (BDA) of `ResidencyBuffer` (`0` if unsupported).
    [[nodiscard]] UInt64 getResidencyBufferDeviceAddress() const noexcept;

    /// @brief Returns the CPU mirror of `PageResidencyEntry` for `virtualPageId` (default invalid if out of range).
    [[nodiscard]] PageResidencyEntry getResidencyEntry(UInt32 virtualPageId) const noexcept;

    /// @brief Reports whether `virtualPageId` is currently resident in a physical slot.
    [[nodiscard]] bool isPageResident(UInt32 virtualPageId) const noexcept;

    /// @brief Returns true if CPU residency changes have not yet been flushed via `syncResidencyTableToGpu`.
    [[nodiscard]] bool isResidencyDirty() const noexcept;

    /// @brief Returns current occupancy, pinned count, eviction count, and VRAM usage statistics.
    [[nodiscard]] PagePoolStats getStats() const noexcept;

private:
    /// @brief Per-physical-slot metadata and intrusive LRU links.
    struct PhysicalSlot
    {
        UInt32 virtualPageId{ kInvalidVirtualPageId };
        PageKey key{};
        UInt64 lastUsedFrame{ 0u };
        UInt32 lruPrev{ kInvalidPhysicalPageSlot };
        UInt32 lruNext{ kInvalidPhysicalPageSlot };
        UInt32 residentDependentCount{ 0u };
        bool inUse{ false };
        bool pinned{ false };
    };

    /// @brief Moves `slot` to the MRU head if it may be evicted, otherwise unlinks it from the LRU list.
    /// @details A slot is an eviction candidate only when it is not pinned, has no resident dependents, and is not
    ///          waiting for its upload (`PendingUpload`). Every LRU mutation goes through here so the rule holds.
    void lruRelink(UInt32 slot) noexcept;

    /// @brief Inserts `slot` at the MRU head of the intrusive LRU list (caller guarantees `!pinned`).
    void lruPushFront(UInt32 slot) noexcept;

    /// @brief Removes `slot` from the intrusive LRU list if linked.
    void lruRemove(UInt32 slot) noexcept;

    /// @brief Marks `[virtualPageId]` dirty for the next `syncResidencyTableToGpu()` flush.
    void markResidencyDirty(UInt32 virtualPageId) noexcept;

    UInt32 m_pageSlotBytes{ 0u };
    UInt32 m_maxPhysicalPages{ 0u };
    UInt32 m_maxVirtualPages{ 0u };

    rhi::resource::BufferRef m_pageBuffer{};
    rhi::resource::BufferRef m_residencyBuffer{};
    gp::UniquePtr<memory::OffsetAllocator> m_virtualPageAllocator{};

    gp::Vector<PhysicalSlot> m_slots{};
    gp::Vector<UInt32> m_freeSlots{};
    gp::Vector<PageResidencyEntry> m_residencyCpu{};

    UInt32 m_lruHead{ kInvalidPhysicalPageSlot };
    UInt32 m_lruTail{ kInvalidPhysicalPageSlot };

    UInt32 m_usedPhysicalPages{ 0u };
    UInt32 m_pinnedPhysicalPages{ 0u };
    UInt32 m_registeredVirtualPages{ 0u };
    UInt32 m_evictionCount{ 0u };

    UInt32 m_dirtyMinVirtualPage{ kInvalidVirtualPageId };
    UInt32 m_dirtyMaxVirtualPage{ 0u };
};

static_assert(sizeof(PageKey) == 8u);
static_assert(std::is_trivially_copyable_v<PageKey>);
static_assert(sizeof(PageResidencyEntry) == 16u);
static_assert(std::is_trivially_copyable_v<PageResidencyEntry>);
static_assert(offsetof(PageResidencyEntry, physicalSlot) == 0u);
static_assert(offsetof(PageResidencyEntry, byteOffset) == 4u);
static_assert(offsetof(PageResidencyEntry, byteSize) == 8u);
static_assert(offsetof(PageResidencyEntry, flags) == 12u);

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::PageResidencyFlags);
