// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGForward.hpp"
#include "resources/Buffer.hpp"                // `BufferRef` needs the complete type.
#include "resources/Texture.hpp"               // `TextureRef` needs the complete type.
#include "shadows/vsm/VsmTypes.hpp"

namespace gp::renderer
{

/// @brief Builds a page-snapped orthographic Reverse-Z directional sun clipmap projection (`VsmProjectionData`).
/// @details Snaps the clipmap center in light space to exact integer multiples of `pageWorldSize`
///          (`2 * halfExtent / kVsmPageTableDim`) so panning the camera reuses cached static shadow pages with 0
///          redraws until new pages scroll into view.
/// @param[in] sunDirection Unit direction pointing toward the sun.
/// @param[in] cameraPosition World-space camera position.
/// @param[in] level Clipmap level `[0 .. kVsmMaxClipmapLevels - 1]`.
/// @param[in] baseHalfExtent Level-0 world-space half-extent (level `L` uses `baseHalfExtent * 2^L`).
/// @param[in] vsmId Virtual shadow map index.
/// @return Populated `VsmProjectionData`.
[[nodiscard]] GP_RENDERER_API VsmProjectionData buildDirectionalClipmapProjection(
    const math::Vector3<Float32>& sunDirection,
    const math::Vector3<Float32>& cameraPosition,
    UInt32 level,
    Float32 baseHalfExtent,
    UInt32 vsmId
) noexcept;

/// @brief Virtual Shadow Map manager owning 16K x 16K virtual page tables, O(1) LRU physical shadow page pool,
///        a `Texture2DArray` physical depth atlas (dynamic + static slices), and dirty-page worklist generation.
/// @details Physical pages live in a `Texture2DArray` (`R32_UInt` storing `asuint(depth)` for lock-free Reverse-Z
///          `InterlockedMax` in compute rasterization): slice `0` stores dynamic shadow depth and slice `1` stores
///          cached static shadow depth when `VsmPoolDesc::enableStaticCache` is true. When camera and lights are still
///          and no dynamic objects intersect visible pages, every visible page hits the LRU cache (`dirtyPages == 0`).
/// @note Render thread only for GPU resource creation, synchronization, and RDG import.
class GP_RENDERER_API VsmPhysicalPagePool final
{
public:
    /// @brief Constructs the VSM virtual page tables and fixed-size physical shadow page pool.
    /// @param[in] desc Pool capacities and GPU allocation flags.
    explicit VsmPhysicalPagePool(const VsmPoolDesc& desc = {}) noexcept;

    /// @brief Releases GPU resources and CPU page tables.
    ~VsmPhysicalPagePool() noexcept;

    VsmPhysicalPagePool(const VsmPhysicalPagePool&) = delete;
    VsmPhysicalPagePool& operator=(const VsmPhysicalPagePool&) = delete;
    VsmPhysicalPagePool(VsmPhysicalPagePool&&) = delete;
    VsmPhysicalPagePool& operator=(VsmPhysicalPagePool&&) = delete;

    /// @brief Returns true if the pool was initialized cleanly.
    /// @return True when virtual and physical capacities and atlas layout are valid.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Registers or updates a VSM projection (`vsmId < maxVirtualMaps`).
    /// @details If the light projection matrix changed (e.g. sun direction rotated or clipmap snapped to a new cell),
    ///          automatically invalidates cached pages belonging to `vsmId`. If identical, preserves all cached pages.
    /// @param[in] vsmId Target VSM slot.
    /// @param[in] projection Updated projection data.
    /// @return True if `vsmId` is valid.
    [[nodiscard]] bool setVirtualMapProjection(UInt32 vsmId, const VsmProjectionData& projection) noexcept;

    /// @brief Updates a directional clipmap projection and scrolls its cached pages by `(deltaPageX, deltaPageY)`.
    /// @details Overlapping interior pages are relocated in-place (`newX = oldX - deltaPageX`,
    ///          `newY = oldY + deltaPageY`) while preserving their `Cached` state so camera motion incurs 0 interior
    ///          redraws. Pages scrolling off the `[0..127]^2` window are returned to the free list, leaving only newly
    ///          exposed edge pages unmapped.
    /// @param[in] vsmId Target VSM slot.
    /// @param[in] projection Updated page-snapped clipmap projection.
    /// @param[in] deltaPageX Integer page-space X scroll delta (`newOriginX - oldOriginX`).
    /// @param[in] deltaPageY Integer page-space Y scroll delta (`newOriginY - oldOriginY`).
    /// @return True if `vsmId` is valid.
    [[nodiscard]] bool scrollVirtualMapPages(
        UInt32 vsmId, const VsmProjectionData& projection, Int32 deltaPageX, Int32 deltaPageY
    ) noexcept;

    /// @brief Begins a new frame: resets per-frame `Requested` bits and dirty worklist counters.
    /// @param[in] frameIndex Monotonic render frame index.
    void beginFrame(UInt64 frameIndex) noexcept;

    /// @brief Processes requested virtual pages (from `VsmMarkPages.hlsl` readback or CPU marking):
    ///        - Clean cached pages hit the LRU cache (0 redraws, not added to `dirtyPages`).
    ///        - Unmapped pages allocate a free physical page (or evict LRU tail) and are added to `dirtyPages`.
    ///        - Dirty mapped pages are touched in LRU and added to `dirtyPages`.
    /// @param[in] requestedPages List of visible virtual pages requested this frame.
    void processRequestedPages(gp::ConstVectorView<VsmPageCoord> requestedPages) noexcept;

    /// @brief Invalidates cached static pages intersecting `[worldMin, worldMax]` across all active VSMs.
    /// @param[in] worldMin World-space AABB minimum corner.
    /// @param[in] worldMax World-space AABB maximum corner.
    void
        invalidateStaticBounds(const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax) noexcept;

    /// @brief Invalidates cached dynamic pages intersecting `[worldMin, worldMax]` across all active VSMs.
    /// @param[in] worldMin World-space AABB minimum corner.
    /// @param[in] worldMax World-space AABB maximum corner.
    void invalidateDynamicBounds(
        const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax
    ) noexcept;

    /// @brief Invalidates all cached pages belonging to a single VSM (e.g. when a light moves or rotates).
    /// @param[in] vsmId Virtual shadow map index.
    void invalidateVirtualMap(UInt32 vsmId) noexcept;

    /// @brief Marks all dirty pages from this frame's `getDirtyPages()` worklist as clean and `Cached` after shadow
    ///        rasterization finishes.
    void commitDirtyPagesRendered() noexcept;

    /// @brief Returns the dirty physical pages that must be rasterized this frame (empty when camera/lights are still).
    /// @return Contiguous view of dirty page records for the current frame.
    [[nodiscard]] gp::ConstVectorView<VsmDirtyPageRecord> getDirtyPages() const noexcept;

    /// @brief Returns the packed `UInt32` page table entry for `(vsmId, pageX, pageY)`.
    /// @param[in] vsmId Virtual shadow map index.
    /// @param[in] pageX Virtual page X coordinate `[0 .. kVsmPageTableDim - 1]`.
    /// @param[in] pageY Virtual page Y coordinate `[0 .. kVsmPageTableDim - 1]`.
    /// @return Packed page table entry, or unmapped sentinel if out of range.
    [[nodiscard]] UInt32 getPageTableEntry(UInt32 vsmId, UInt32 pageX, UInt32 pageY) const noexcept;

    /// @brief Computes the 2D page-grid coordinates `(outPageX, outPageY)` of a physical page slot inside the atlas.
    /// @param[in] physicalPageIndex Physical page slot index `[0 .. maxPhysicalPages - 1]`.
    /// @param[out] outPageX Horizontal page coordinate in `[0 .. atlasPagesX - 1]`.
    /// @param[out] outPageY Vertical page coordinate in `[0 .. atlasPagesY - 1]`.
    /// @return True if `physicalPageIndex` is within bounds.
    [[nodiscard]] bool
        getPhysicalPageCoord(UInt32 physicalPageIndex, UInt32& outPageX, UInt32& outPageY) const noexcept;

    /// @brief Computes the top-left texel origin `(outTexelX, outTexelY)` of a physical page inside the atlas.
    /// @param[in] physicalPageIndex Physical page slot index `[0 .. maxPhysicalPages - 1]`.
    /// @param[out] outTexelX Horizontal texel origin (`pageX * kVsmPageSize`).
    /// @param[out] outTexelY Vertical texel origin (`pageY * kVsmPageSize`).
    /// @return True if `physicalPageIndex` is within bounds.
    [[nodiscard]] bool
        getPhysicalPageTexelOrigin(UInt32 physicalPageIndex, UInt32& outTexelX, UInt32& outTexelY) const noexcept;

    /// @brief Returns the GPU virtual page table buffer (`UInt32[maxVirtualMaps * kVsmPagesPerMap]`), or null.
    /// @return Non-owning pointer to the GPU page table buffer, or `nullptr` if CPU-only.
    [[nodiscard]] rhi::resource::Buffer* getPageTableBuffer() const noexcept;

    /// @brief Returns the GPU physical shadow page pool `Texture2DArray` (`R32_UInt`), or null.
    /// @details Slice `kVsmPhysicalSliceDynamic` (`0`) stores dynamic depth; slice `kVsmPhysicalSliceStatic` (`1`)
    ///          stores cached static depth when static caching is enabled.
    /// @return Non-owning pointer to the physical page pool texture array, or `nullptr` if CPU-only.
    [[nodiscard]] rhi::resource::Texture* getPhysicalPagePoolTexture() const noexcept;

    /// @brief Returns the number of physical pages along the atlas X axis.
    /// @return Atlas width in pages.
    [[nodiscard]] UInt32 getAtlasPagesX() const noexcept
    {
        return m_atlasPagesX;
    }

    /// @brief Returns the number of `Texture2DArray` slices (`2` with static cache, `1` without).
    /// @return Slice count.
    [[nodiscard]] UInt32 getArraySliceCount() const noexcept
    {
        return m_arraySliceCount;
    }

    /// @brief Returns the active projection table (`maxVirtualMaps` entries) for GPU upload.
    /// @return Contiguous view over the pool's `VsmProjectionData` array.
    [[nodiscard]] gp::ConstVectorView<VsmProjectionData> getProjections() const noexcept
    {
        return gp::ConstVectorView<VsmProjectionData>(m_projections.data(), m_projections.size());
    }

    /// @brief Uploads CPU page table state to `getPageTableBuffer()`.
    /// @return True if the buffer was mapped and updated.
    [[nodiscard]] bool syncPageTableToGpu() noexcept;

    /// @brief Imports the GPU page table buffer and physical `Texture2DArray` into an RDG frame graph.
    /// @param[in,out] builder Active render graph builder.
    /// @return Populated `VsmFrameData` with imported handles (invalid handles if CPU-only).
    [[nodiscard]] VsmFrameData importIntoGraph(gp::rdg::RDGBuilder& builder) const noexcept;

    /// @brief Releases GPU resources while preserving CPU configuration; safe to call before RHI teardown.
    void releaseGpuResources() noexcept;

    /// @brief Returns current frame caching, dirty-page, atlas layout, and eviction statistics.
    /// @return Telemetry snapshot.
    [[nodiscard]] VsmPoolStats getStats() const noexcept;

private:
    /// @brief One physical `128x128` shadow page slot in the O(1) LRU cache.
    struct PhysicalPageSlot
    {
        UInt32 flatVirtualIndex{ 0xFFFFFFFFu };
        UInt64 lastUsedFrame{ 0u };
        UInt32 lruPrev{ 0xFFFFFFFFu };
        UInt32 lruNext{ 0xFFFFFFFFu };
        bool inUse{ false };
    };

    /// @brief Inserts `slotIdx` at the most-recently-used head of the intrusive LRU list.
    /// @param[in] slotIdx Physical slot index.
    void lruPushFront(UInt32 slotIdx) noexcept;

    /// @brief Unlinks `slotIdx` from the intrusive LRU list in O(1) time.
    /// @param[in] slotIdx Physical slot index.
    void lruRemove(UInt32 slotIdx) noexcept;

    /// @brief Projects `[worldMin, worldMax]` into each active VSM and marks overlapping pages with `dirtyFlag`.
    /// @param[in] worldMin World-space AABB minimum corner.
    /// @param[in] worldMax World-space AABB maximum corner.
    /// @param[in] dirtyFlag `DirtyStatic` or `DirtyDynamic`.
    void invalidateBoundsInternal(
        const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax, VsmPageFlags dirtyFlag
    ) noexcept;

    UInt32 m_maxVirtualMaps{ 0u };
    UInt32 m_maxPhysicalPages{ 0u };
    UInt32 m_atlasPagesX{ 0u };
    UInt32 m_atlasPagesY{ 0u };
    UInt32 m_atlasWidth{ 0u };
    UInt32 m_atlasHeight{ 0u };
    UInt32 m_arraySliceCount{ 0u };
    UInt64 m_frameIndex{ 0u };

    gp::Vector<VsmProjectionData> m_projections{};
    gp::Vector<bool> m_mapActive{};
    gp::Vector<UInt32> m_pageTableCpu{};
    gp::Vector<PhysicalPageSlot> m_physicalSlots{};
    gp::Vector<UInt32> m_freeSlots{};
    gp::Vector<VsmDirtyPageRecord> m_dirtyPages{};
    gp::Vector<UInt32> m_scrollScratch{};

    rhi::resource::BufferRef m_pageTableBuffer{};
    rhi::resource::TextureRef m_physicalPagePool{};

    UInt32 m_lruHead{ 0xFFFFFFFFu };
    UInt32 m_lruTail{ 0xFFFFFFFFu };
    UInt32 m_allocatedPhysicalPages{ 0u };
    UInt32 m_cachedHitsThisFrame{ 0u };
    UInt32 m_evictionsThisFrame{ 0u };
    UInt64 m_totalCachedRedrawsSkipped{ 0u };
};

}   // namespace gp::renderer
