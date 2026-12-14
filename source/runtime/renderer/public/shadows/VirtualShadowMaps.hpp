// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // `BufferRef` needs the complete type.
#include "templates/Enums.hpp"
#include <cstddef>                             // IWYU pragma: keep
#include <type_traits>

namespace gp::renderer
{

/// @brief Virtual shadow map resolution along each axis (16K x 16K).
inline constexpr UInt32 kVsmVirtualResolution = 16384u;

/// @brief Texel edge size of one physical shadow page (128 x 128 texels).
inline constexpr UInt32 kVsmPageSize = 128u;

/// @brief Virtual page table dimension along each axis (`16384 / 128 = 128` pages per side).
inline constexpr UInt32 kVsmPageTableDim = kVsmVirtualResolution / kVsmPageSize;

/// @brief Total virtual pages per single 16K x 16K VSM (`128 * 128 = 16,384`).
inline constexpr UInt32 kVsmPagesPerMap = kVsmPageTableDim * kVsmPageTableDim;

/// @brief Maximum directional sun clipmap levels.
inline constexpr UInt32 kVsmMaxClipmapLevels = 8u;

/// @brief Number of cubemap faces for a point-light VSM.
inline constexpr UInt32 kVsmPointLightFaceCount = 6u;

/// @brief Sentinel packed physical page index meaning "unmapped" (16-bit mask `0xFFFFu`).
inline constexpr UInt32 kVsmUnmappedPhysicalPage = 0xFFFFu;

/// @brief Bitmask flags stored in the high 16 bits of each `UInt32` virtual page table entry.
enum class VsmPageFlags : UInt32
{
    None = 0u,
    Requested = 1u << 16u,      ///< Set by `VsmMarkPages.hlsl` when visible scene depth projects into this page.
    Allocated = 1u << 17u,      ///< Mapped to a valid physical page index in bits `[0..15]`.
    DirtyStatic = 1u << 18u,    ///< Static geometry must be rasterized into this physical page.
    DirtyDynamic = 1u << 19u,   ///< Dynamic geometry invalidated this page; re-rasterize before shading.
    Cached = 1u << 20u,         ///< Valid cached depth in physical pool (0 redraws when neither dirty bit is set).
};

/// @brief Light projection kind owning a 16K x 16K virtual shadow map.
enum class VsmLightType : UInt32
{
    DirectionalClipmap = 0u,   ///< Orthographic sun clipmap level (snapped to world page multiples).
    Spot = 1u,                 ///< Perspective spot light shadow map.
    PointFace = 2u,            ///< One of 6 perspective cubemap faces for a point light.
};

/// @brief Packs a physical page index `[0..65534]` (or `kVsmUnmappedPhysicalPage`) and `VsmPageFlags` into one
/// `UInt32`.
[[nodiscard]] constexpr UInt32 packVsmPageEntry(const UInt32 physicalPageIndex, const VsmPageFlags flags) noexcept
{
    return (physicalPageIndex & kVsmUnmappedPhysicalPage) | static_cast<UInt32>(flags);
}

/// @brief Extracts the 16-bit physical page index (`kVsmUnmappedPhysicalPage` if unmapped).
[[nodiscard]] constexpr UInt32 unpackVsmPhysicalPage(const UInt32 entry) noexcept
{
    return entry & kVsmUnmappedPhysicalPage;
}

/// @brief Extracts the `VsmPageFlags` bitmask from a packed page table entry.
[[nodiscard]] constexpr VsmPageFlags unpackVsmPageFlags(const UInt32 entry) noexcept
{
    return static_cast<VsmPageFlags>(entry & ~kVsmUnmappedPhysicalPage);
}

/// @brief Reports whether a packed page table entry requires shadow rasterization this frame.
[[nodiscard]] constexpr bool isVsmPageDirty(const UInt32 entry) noexcept
{
    const UInt32 dirtyMask =
        static_cast<UInt32>(VsmPageFlags::DirtyStatic) | static_cast<UInt32>(VsmPageFlags::DirtyDynamic);
    return (entry & dirtyMask) != 0u;
}

/// @brief Reports whether a packed page table entry is validly cached and needs 0 redraws.
[[nodiscard]] constexpr bool isVsmPageCleanCached(const UInt32 entry) noexcept
{
    const UInt32 reqMask = static_cast<UInt32>(VsmPageFlags::Allocated) | static_cast<UInt32>(VsmPageFlags::Cached);
    return ((entry & reqMask) == reqMask) && !isVsmPageDirty(entry);
}

/// @brief GPU projection record for one 16K x 16K Virtual Shadow Map (96 bytes, six `float4` loads).
struct VsmProjectionData
{
public:
    Float32 viewProj[16]{};           ///< Column-major Reverse-Z light view-projection matrix.
    Float32 worldCenterExtent[4]{};   ///< `xyz`: world-space clipmap/light center, `w`: half-extent in world units.
    UInt32 pageTableOffset{ 0u };     ///< Base index in flat `gVsmPageTable` (`vsmId * kVsmPagesPerMap`).
    UInt32 clipmapLevel{ 0u };        ///< Clipmap level `[0..7]` for directional sun, or face index `[0..5]` for point.
    VsmLightType lightType{ VsmLightType::DirectionalClipmap };   ///< Directional clipmap, spot, or point face.
    UInt32 lightId{ 0u };                                         ///< Owning scene light ID.
};

/// @brief One requested virtual page coordinate `(vsmId, pageX, pageY)`.
struct VsmPageCoord
{
public:
    UInt32 vsmId{ 0u };   ///< Virtual shadow map index `[0 .. mapCount - 1]`.
    UInt16 pageX{ 0u };   ///< Virtual page X `[0 .. 127]`.
    UInt16 pageY{ 0u };   ///< Virtual page Y `[0 .. 127]`.
};

/// @brief One dirty physical page scheduled for micropolygon shadow rasterization (`VsmRasterShadow.hlsl`, 16 bytes).
struct VsmDirtyPageRecord
{
public:
    UInt32 vsmId{ 0u };               ///< Owning VSM index.
    UInt32 physicalPageIndex{ 0u };   ///< Target physical page slot in `VsmPhysicalPool`.
    UInt32 pageX{ 0u };               ///< Virtual page X `[0 .. 127]`.
    UInt32 pageY{ 0u };               ///< Virtual page Y `[0 .. 127]`.
};

/// @brief `$Globals` uniform block for `VsmMarkPages.hlsl` (96 bytes).
struct VsmMarkPagesParams
{
public:
    Float32 invViewProj[16]{};   ///< Inverse jittered camera view-projection for world reconstruction.
    Float32 cameraPos[4]{};      ///< `xyz`: camera world position, `w`: base clipmap world half-extent.
    UInt32 markParams[4]{};      ///< `x`: depth width, `y`: depth height, `z`: clipmap count, `w`: total VSM count.
};

/// @brief `$Globals` uniform block for `VsmRasterShadow.hlsl` (80 bytes).
struct VsmRasterShadowParams
{
public:
    Float32 lightViewProj[16]{};   ///< Column-major Reverse-Z light view-projection for the target VSM.
    UInt32 rasterParams[4]{};      ///< `x`: physicalPageIndex, `y`: virtualPageX, `z`: virtualPageY, `w`: clusterIndex.
};

/// @brief Creation parameters for `VsmPhysicalPagePool`.
struct VsmPoolDesc
{
public:
    UInt32 maxVirtualMaps{ 16u };      ///< Max 16K x 16K VSMs (e.g. 8 directional clipmaps + spot + 6 point faces).
    UInt32 maxPhysicalPages{ 256u };   ///< Physical `128x128` Reverse-Z depth pages in VRAM (`256 * 64 KiB = 16 MiB`).
    bool allocateGpuBuffers{ true };   ///< Create GPU `PageTable` and `PhysicalDepthPool` buffers via RHI.
};

/// @brief Telemetry snapshot for `VsmPhysicalPagePool`.
struct VsmPoolStats
{
public:
    UInt32 virtualMapCount{ 0u };
    UInt32 maxPhysicalPages{ 0u };
    UInt32 allocatedPhysicalPages{ 0u };
    UInt32 cachedHitsThisFrame{ 0u };
    UInt32 dirtyPagesThisFrame{ 0u };
    UInt32 evictionsThisFrame{ 0u };
    UInt64 totalCachedRedrawsSkipped{ 0u };
};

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
///        static/dynamic invalidation, and dirty-page worklist generation (`RND-1204`).
/// @details When camera and lights are still and no dynamic objects intersect visible pages, every visible page hits
///          the LRU physical cache (`dirtyPagesThisFrame == 0u`, `cachedHitsThisFrame == requestedCount`) — retiring
///          uncached per-frame CSM redraws.
class GP_RENDERER_API VsmPhysicalPagePool final
{
public:
    /// @brief Constructs the VSM virtual page tables and fixed-size physical shadow page pool.
    /// @param[in] desc Pool capacities.
    explicit VsmPhysicalPagePool(const VsmPoolDesc& desc = {}) noexcept;

    /// @brief Releases GPU buffers and CPU page tables.
    ~VsmPhysicalPagePool() noexcept;

    VsmPhysicalPagePool(const VsmPhysicalPagePool&) = delete;
    VsmPhysicalPagePool& operator=(const VsmPhysicalPagePool&) = delete;
    VsmPhysicalPagePool(VsmPhysicalPagePool&&) = delete;
    VsmPhysicalPagePool& operator=(VsmPhysicalPagePool&&) = delete;

    /// @brief Returns true if the pool was initialized cleanly.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Registers or updates a VSM projection (`vsmId < maxVirtualMaps`).
    /// @details If the light projection matrix changed (e.g. sun direction rotated or clipmap snapped to a new cell),
    ///          automatically invalidates cached pages belonging to `vsmId`. If identical, preserves all cached pages!
    /// @param[in] vsmId Target VSM slot.
    /// @param[in] projection Updated projection data.
    /// @return True if `vsmId` is valid.
    [[nodiscard]] bool setVirtualMapProjection(UInt32 vsmId, const VsmProjectionData& projection) noexcept;

    /// @brief Begins a new frame: resets per-frame `Requested` bits and dirty worklist counters.
    /// @param[in] frameIndex Monotonic render frame index.
    void beginFrame(UInt64 frameIndex) noexcept;

    /// @brief Processes requested virtual pages (from `VsmMarkPages.hlsl` readback or CPU marking):
    ///        - Clean cached pages hit the LRU cache (0 redraws, NOT added to `dirtyPages`).
    ///        - Unmapped pages allocate a free physical page (or evict LRU) and are added to `dirtyPages`.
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

    /// @brief Marks all dirty pages from this frame's `getDirtyPages()` worklist as clean & `Cached` after shadow
    ///        rasterization finishes.
    void commitDirtyPagesRendered() noexcept;

    /// @brief Returns the dirty physical pages that MUST be rasterized this frame (empty when camera/lights are
    /// still!).
    [[nodiscard]] gp::ConstVectorView<VsmDirtyPageRecord> getDirtyPages() const noexcept;

    /// @brief Returns the packed `UInt32` page table entry for `(vsmId, pageX, pageY)`.
    [[nodiscard]] UInt32 getPageTableEntry(UInt32 vsmId, UInt32 pageX, UInt32 pageY) const noexcept;

    /// @brief Returns the GPU virtual page table buffer (`UInt32[maxVirtualMaps * kVsmPagesPerMap]`), or null.
    [[nodiscard]] rhi::resource::Buffer* getPageTableBuffer() const noexcept;

    /// @brief Returns the GPU physical shadow depth pool buffer (`UInt32[maxPhysicalPages * 128 * 128]`), or null.
    [[nodiscard]] rhi::resource::Buffer* getPhysicalDepthBuffer() const noexcept;

    /// @brief Uploads CPU page table state to `getPageTableBuffer()`.
    [[nodiscard]] bool syncPageTableToGpu() noexcept;

    /// @brief Returns current frame caching, dirty-page, and eviction statistics.
    [[nodiscard]] VsmPoolStats getStats() const noexcept;

private:
    /// @brief One physical `128x128` shadow page slot in the LRU cache.
    struct PhysicalPageSlot
    {
        UInt32 flatVirtualIndex{ 0xFFFFFFFFu };
        UInt64 lastUsedFrame{ 0u };
        UInt32 lruPrev{ 0xFFFFFFFFu };
        UInt32 lruNext{ 0xFFFFFFFFu };
        bool inUse{ false };
    };

    void lruPushFront(UInt32 slotIdx) noexcept;
    void lruRemove(UInt32 slotIdx) noexcept;
    void invalidateBoundsInternal(
        const math::Vector3<Float32>& worldMin, const math::Vector3<Float32>& worldMax, VsmPageFlags dirtyFlag
    ) noexcept;

    UInt32 m_maxVirtualMaps{ 0u };
    UInt32 m_maxPhysicalPages{ 0u };
    UInt64 m_frameIndex{ 0u };

    gp::Vector<VsmProjectionData> m_projections{};
    gp::Vector<bool> m_mapActive{};
    gp::Vector<UInt32> m_pageTableCpu{};
    gp::Vector<PhysicalPageSlot> m_physicalSlots{};
    gp::Vector<UInt32> m_freeSlots{};
    gp::Vector<VsmDirtyPageRecord> m_dirtyPages{};

    rhi::resource::BufferRef m_pageTableBuffer{};
    rhi::resource::BufferRef m_physicalDepthBuffer{};

    UInt32 m_lruHead{ 0xFFFFFFFFu };
    UInt32 m_lruTail{ 0xFFFFFFFFu };
    UInt32 m_allocatedPhysicalPages{ 0u };
    UInt32 m_cachedHitsThisFrame{ 0u };
    UInt32 m_evictionsThisFrame{ 0u };
    UInt64 m_totalCachedRedrawsSkipped{ 0u };
};

static_assert(sizeof(VsmProjectionData) == 96u);
static_assert(std::is_trivially_copyable_v<VsmProjectionData>);
static_assert(sizeof(VsmPageCoord) == 8u);
static_assert(std::is_trivially_copyable_v<VsmPageCoord>);
static_assert(sizeof(VsmDirtyPageRecord) == 16u);
static_assert(std::is_trivially_copyable_v<VsmDirtyPageRecord>);
static_assert(sizeof(VsmMarkPagesParams) == 96u);
static_assert(std::is_trivially_copyable_v<VsmMarkPagesParams>);
static_assert(sizeof(VsmRasterShadowParams) == 80u);
static_assert(std::is_trivially_copyable_v<VsmRasterShadowParams>);

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::VsmPageFlags);
