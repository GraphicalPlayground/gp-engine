// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Bitwise.hpp"   // IWYU pragma: keep
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Virtual shadow map resolution along each axis (16K x 16K).
inline constexpr UInt32 kVsmVirtualResolution = 16384u;

/// @brief Base-2 logarithm of `kVsmPageSize` (`2^7 = 128` texels per page edge).
inline constexpr UInt32 kVsmLog2PageSize = 7u;

/// @brief Texel edge size of one physical shadow page (`128 x 128` texels).
inline constexpr UInt32 kVsmPageSize = 1u << kVsmLog2PageSize;

/// @brief Virtual page table dimension along each axis (`16384 / 128 = 128` pages per side).
inline constexpr UInt32 kVsmPageTableDim = kVsmVirtualResolution / kVsmPageSize;

/// @brief Pages per side of the blocks drawn in one pass: neighboring new pages then share one walk of the casters.
inline constexpr UInt32 kVsmPageBlockDim = 8u;

/// @brief Total virtual pages per single 16K x 16K VSM (`128 * 128 = 16,384`).
inline constexpr UInt32 kVsmPagesPerMap = kVsmPageTableDim * kVsmPageTableDim;

/// @brief Maximum directional sun clipmap levels.
inline constexpr UInt32 kVsmMaxClipmapLevels = 8u;

/// @brief Number of cubemap faces for a point-light VSM.
inline constexpr UInt32 kVsmPointLightFaceCount = 6u;

/// @brief Sentinel packed physical page index meaning "unmapped" (16-bit mask `0xFFFFu`).
inline constexpr UInt32 kVsmUnmappedPhysicalPage = 0xFFFFu;

/// @brief Physical page pool `Texture2DArray` slice index storing dynamic shadow depth.
inline constexpr UInt32 kVsmPhysicalSliceDynamic = 0u;

/// @brief Physical page pool `Texture2DArray` slice index storing cached static shadow depth.
inline constexpr UInt32 kVsmPhysicalSliceStatic = 1u;

/// @brief Number of `Texture2DArray` slices when static/dynamic separation is enabled.
inline constexpr UInt32 kVsmPhysicalSliceCountWithStatic = 2u;

/// @brief Default maximum physical pages allocated by `DeferredRenderer` when `r.Shadow.Virtual.Enable` is on.
inline constexpr UInt32 kVsmDefaultMaxPhysicalPages = 256u;

/// @brief Default maximum virtual shadow maps managed by `DeferredRenderer` (clipmaps + spot lights + point faces).
inline constexpr UInt32 kVsmDefaultMaxVirtualMaps = 32u;

/// @brief Bitmask flags stored in the high 16 bits of each `UInt32` virtual page table entry.
enum class VsmPageFlags : UInt32
{
    None = 0u,
    Requested = 1u << 16u,      ///< Set by `VsmMarkPages.hlsl` when visible scene depth projects into this page.
    Allocated = 1u << 17u,      ///< Mapped to a valid physical page index in bits `[0..15]`.
    DirtyStatic = 1u << 18u,    ///< Static geometry must be rasterized into the static slice of this physical page.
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
///        `UInt32`.
/// @param[in] physicalPageIndex Physical page slot index, or `kVsmUnmappedPhysicalPage`.
/// @param[in] flags Page state flags stored in bits `[16..31]`.
/// @return Packed 32-bit page table entry.
[[nodiscard]] constexpr UInt32 packVsmPageEntry(const UInt32 physicalPageIndex, const VsmPageFlags flags) noexcept
{
    return (physicalPageIndex & kVsmUnmappedPhysicalPage) | static_cast<UInt32>(flags);
}

/// @brief Extracts the 16-bit physical page index (`kVsmUnmappedPhysicalPage` if unmapped).
/// @param[in] entry Packed 32-bit page table entry.
/// @return Physical page slot index in `[0..65534]`, or `kVsmUnmappedPhysicalPage`.
[[nodiscard]] constexpr UInt32 unpackVsmPhysicalPage(const UInt32 entry) noexcept
{
    return entry & kVsmUnmappedPhysicalPage;
}

/// @brief Extracts the `VsmPageFlags` bitmask from a packed page table entry.
/// @param[in] entry Packed 32-bit page table entry.
/// @return High-word `VsmPageFlags` bitmask.
[[nodiscard]] constexpr VsmPageFlags unpackVsmPageFlags(const UInt32 entry) noexcept
{
    return static_cast<VsmPageFlags>(entry & ~kVsmUnmappedPhysicalPage);
}

/// @brief Reports whether a packed page table entry requires shadow rasterization this frame.
/// @param[in] entry Packed 32-bit page table entry.
/// @return True when either `DirtyStatic` or `DirtyDynamic` is set.
[[nodiscard]] constexpr bool isVsmPageDirty(const UInt32 entry) noexcept
{
    const UInt32 dirtyMask =
        static_cast<UInt32>(VsmPageFlags::DirtyStatic) | static_cast<UInt32>(VsmPageFlags::DirtyDynamic);
    return (entry & dirtyMask) != 0u;
}

/// @brief Reports whether a packed page table entry is validly cached and needs 0 redraws.
/// @param[in] entry Packed 32-bit page table entry.
/// @return True when `Allocated` and `Cached` are set and neither dirty bit is set.
[[nodiscard]] constexpr bool isVsmPageCleanCached(const UInt32 entry) noexcept
{
    const UInt32 reqMask = static_cast<UInt32>(VsmPageFlags::Allocated) | static_cast<UInt32>(VsmPageFlags::Cached);
    return ((entry & reqMask) == reqMask) && !isVsmPageDirty(entry);
}

/// @brief Computes compact 2D atlas page grid dimensions covering `maxPhysicalPages`.
/// @details Picks a power-of-two width (`pagesX`) near `sqrt(maxPhysicalPages)` clamped to `kVsmPageTableDim`
///          (`128`, i.e., 16,384 texels), and sets `pagesY = ceil(maxPhysicalPages / pagesX)`.
/// @param[in] maxPhysicalPages Requested physical page capacity.
/// @param[out] outPagesX Number of physical pages along the atlas X axis (power of two).
/// @param[out] outPagesY Number of physical pages along the atlas Y axis.
/// @return True when a valid non-empty atlas within `kVsmVirtualResolution` per axis exists.
[[nodiscard]] constexpr bool
    computeVsmAtlasLayout(const UInt32 maxPhysicalPages, UInt32& outPagesX, UInt32& outPagesY) noexcept
{
    if (maxPhysicalPages == 0u || maxPhysicalPages >= kVsmUnmappedPhysicalPage)
    {
        outPagesX = 0u;
        outPagesY = 0u;
        return false;
    }

    UInt32 pagesX = 1u;
    while (pagesX < kVsmPageTableDim && (pagesX * pagesX) < maxPhysicalPages)
    {
        pagesX <<= 1u;
    }

    const UInt32 pagesY = gp::math::divideAndRoundUp(maxPhysicalPages, pagesX);
    if (pagesY == 0u || pagesY > kVsmPageTableDim)
    {
        outPagesX = 0u;
        outPagesY = 0u;
        return false;
    }

    outPagesX = pagesX;
    outPagesY = pagesY;
    return true;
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
    UInt32 physicalPageIndex{ 0u };   ///< Target physical page slot in `VSM.PhysicalPagePool`.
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

/// @brief `$Globals` uniform block for `VsmRasterShadow.hlsl` (96 bytes).
struct VsmRasterShadowParams
{
public:
    Float32 lightViewProj[16]{};   ///< Column-major Reverse-Z light view-projection for the target VSM.
    UInt32 rasterParams[4]{};      ///< `x`: physicalPageIndex, `y`: virtualPageX, `z`: virtualPageY, `w`: clusterIndex.
    UInt32 poolParams[4]{};        ///< `x`: atlasPagesX, `y`: sliceIndex (0=dynamic, 1=static), `z`: 0, `w`: 0.
};

/// @brief Creation parameters for `VsmPhysicalPagePool`.
struct VsmPoolDesc
{
public:
    UInt32 maxVirtualMaps{ kVsmDefaultMaxVirtualMaps };       ///< Max 16K x 16K VSMs (clipmaps + local lights).
    UInt32 maxPhysicalPages{ kVsmDefaultMaxPhysicalPages };   ///< Physical `128x128` Reverse-Z depth pages in VRAM.
    bool enableStaticCache{
        true
    };   ///< Allocate 2 `Texture2DArray` slices (0 = dynamic, 1 = static); false = 1 slice.
    bool allocateGpuBuffers{
        true
    };   ///< Create GPU `PageTable` buffer and `PhysicalPagePool` `Texture2DArray` via RHI.
};

/// @brief Telemetry snapshot for `VsmPhysicalPagePool`, exposed to the editor and diagnostics.
struct VsmPoolStats
{
public:
    UInt32 virtualMapCount{ 0u };             ///< Active virtual shadow maps registered in the pool.
    UInt32 maxVirtualMaps{ 0u };              ///< Maximum virtual shadow map capacity.
    UInt32 maxPhysicalPages{ 0u };            ///< Total physical `128x128` page slots in the pool.
    UInt32 allocatedPhysicalPages{ 0u };      ///< Physical page slots currently mapped in the LRU cache.
    UInt32 freePhysicalPages{ 0u };           ///< Unallocated physical page slots currently in the free list.
    UInt32 atlasPagesX{ 0u };                 ///< Physical atlas width in pages.
    UInt32 atlasPagesY{ 0u };                 ///< Physical atlas height in pages.
    UInt32 atlasWidth{ 0u };                  ///< Physical atlas width in texels (`atlasPagesX * 128`).
    UInt32 atlasHeight{ 0u };                 ///< Physical atlas height in texels (`atlasPagesY * 128`).
    UInt32 arraySliceCount{ 0u };             ///< `Texture2DArray` slices (`2` = dynamic + static, `1` = dynamic only).
    UInt32 cachedHitsThisFrame{ 0u };         ///< Requested pages served directly from cache with 0 redraws this frame.
    UInt32 dirtyPagesThisFrame{ 0u };         ///< Dirty pages queued for shadow rasterization this frame.
    UInt32 evictionsThisFrame{ 0u };          ///< LRU physical page evictions performed this frame.
    UInt32 markedPagesThisFrame{ 0u };        ///< Unique virtual pages marked from SceneDepth/VisBuffer this frame.
    UInt64 totalCachedRedrawsSkipped{ 0u };   ///< Cumulative cached page hits across frames.
    UInt64 vramBytes{ 0u };                   ///< Total GPU memory of the physical page pool texture and page table.
    bool isEnabled{ false };                  ///< True when `r.Shadow.Virtual.Enable` is active this frame.
};

/// @brief Per-frame Virtual Shadow Map RDG resources published on the blackboard by `addShadowPasses`.
struct VsmFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(VsmFrameData);

    /// @brief Imported `VSM.PageTable` structured buffer (`UInt32[maxVirtualMaps * kVsmPagesPerMap]`).
    gp::rdg::RDGBufferHandle pageTable{};

    /// @brief Imported `VSM.PhysicalPagePool` `Texture2DArray` (`R32_UInt`, dynamic slice 0 + static slice 1).
    gp::rdg::RDGTextureHandle physicalPagePool{};

    /// @brief Per-pixel `R32_UInt` marked-page visualization texture written by `VsmMarkPages` (invalid when inactive).
    gp::rdg::RDGTextureHandle markedPagesVis{};

    /// @brief `VsmMarkStats` structured buffer written by `VsmMarkPages` (invalid when inactive).
    gp::rdg::RDGBufferHandle markStats{};

    /// @brief Uploaded `VSM.Projections` structured buffer (`VsmProjectionData[activeVirtualMapCount]`).
    gp::rdg::RDGBufferHandle projections{};

    /// @brief Screen-space SMRT VSM shadow mask (`R16_Float`) written by `VsmProjection` (invalid when inactive).
    gp::rdg::RDGTextureHandle shadowMask{};

    /// @brief Number of physical pages per row in `physicalPagePool`.
    UInt32 atlasPagesX{ 0u };

    /// @brief Number of slices in `physicalPagePool` (`1` or `2`).
    UInt32 arraySliceCount{ 0u };

    /// @brief Active virtual shadow map count for this frame.
    UInt32 activeVirtualMapCount{ 0u };

    /// @brief True when Virtual Shadow Maps are active for this frame (`r.Shadow.Virtual.Enable`).
    bool isEnabled{ false };
};

static_assert(sizeof(VsmProjectionData) == 96u);
static_assert(std::is_trivially_copyable_v<VsmProjectionData>);
static_assert(sizeof(VsmPageCoord) == 8u);
static_assert(std::is_trivially_copyable_v<VsmPageCoord>);
static_assert(sizeof(VsmDirtyPageRecord) == 16u);
static_assert(std::is_trivially_copyable_v<VsmDirtyPageRecord>);
static_assert(sizeof(VsmMarkPagesParams) == 96u);
static_assert(std::is_trivially_copyable_v<VsmMarkPagesParams>);
static_assert(sizeof(VsmRasterShadowParams) == 96u);
static_assert(std::is_trivially_copyable_v<VsmRasterShadowParams>);

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::VsmPageFlags);
