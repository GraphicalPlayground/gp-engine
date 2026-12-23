// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "shadows/vsm/VsmTypes.hpp"
#include <cmath>
#include <type_traits>

namespace gp::renderer
{

/// @brief Maximum mip levels in a single 128x128-page virtual shadow map (`log2(128) + 1 = 8`).
inline constexpr UInt32 kVsmMaxMipLevels = 8u;

/// @brief Bit 31 of a `VsmMarkedPages` debug texel indicating that a virtual page was marked at this pixel.
inline constexpr UInt32 kVsmMarkedVisValidBit = 1u << 31u;

/// @brief GPU atomic statistics written by `VsmMarkPages.hlsl` (32 bytes, 8 `UInt32` counters).
struct VsmMarkStats
{
public:
    UInt32 uniquePagesMarked{ 0u };   ///< Distinct virtual pages transitioned from unrequested to requested.
    UInt32 pixelsMarked{ 0u };        ///< Total screen pixels that projected into a valid VSM page.
    UInt32 reserved0{ 0u };
    UInt32 reserved1{ 0u };
    UInt32 levelPagesMarked[4u]{};   ///< Distinct pages marked per directional clipmap level `[0..3]`.
};

static_assert(sizeof(VsmMarkStats) == 32u);
static_assert(std::is_trivially_copyable_v<VsmMarkStats>);

/// @brief Maximum unique GPU-marked virtual pages recorded per frame in `VsmMarkFeedback`.
inline constexpr UInt32 kVsmMaxFeedbackPages = 4096u;

/// @brief GPU-to-CPU readback payload combining `VsmMarkStats` with the packed unique requested virtual pages.
struct VsmMarkFeedback
{
public:
    VsmMarkStats stats{};                         ///< Atomic unique-page and per-clipmap counters.
    UInt32 packedPages[kVsmMaxFeedbackPages]{};   ///< Packed `packVsmMarkedPageVis(vsmId, level, pageCoord)` entries.
};

static_assert(sizeof(VsmMarkFeedback) == sizeof(VsmMarkStats) + kVsmMaxFeedbackPages * sizeof(UInt32));
static_assert(std::is_trivially_copyable_v<VsmMarkFeedback>);

/// @brief `$Globals` uniform block for `VsmMarkPages.hlsl:clearRequestedCS` (16 bytes).
struct VsmClearRequestedParams
{
public:
    UInt32 pageEntryCount{ 0u };   ///< Total `UInt32` entries to clear (`activeVirtualMaps * kVsmPagesPerMap`).
    UInt32 reserved0{ 0u };
    UInt32 reserved1{ 0u };
    UInt32 reserved2{ 0u };
};

static_assert(sizeof(VsmClearRequestedParams) == 16u);
static_assert(std::is_trivially_copyable_v<VsmClearRequestedParams>);

/// @brief Packs a marked virtual page's coordinates and clipmap/mip level into one `R32_UInt` debug texel.
/// @details Bit layout (mirrors `packVsmMarkedPageVis` in `VirtualShadowMaps.hlsli`):
///          - `[0..6]`   `pageX` (`0..127`)
///          - `[7..13]`  `pageY` (`0..127`)
///          - `[14..17]` `level` (`0..15`, clipmap level or local-light mip level)
///          - `[18..25]` `vsmId` (`0..255`)
///          - `[31]`     valid bit (`kVsmMarkedVisValidBit`)
/// @param[in] vsmId Virtual shadow map index.
/// @param[in] level Selected clipmap or mip level.
/// @param[in] pageX Virtual page X coordinate `[0..127]`.
/// @param[in] pageY Virtual page Y coordinate `[0..127]`.
/// @return Packed 32-bit visualization texel.
[[nodiscard]] constexpr UInt32
    packVsmMarkedPageVis(const UInt32 vsmId, const UInt32 level, const UInt32 pageX, const UInt32 pageY) noexcept
{
    return kVsmMarkedVisValidBit | ((vsmId & 0xFFu) << 18u) | ((level & 0xFu) << 14u) | ((pageY & 0x7Fu) << 7u) |
           (pageX & 0x7Fu);
}

/// @brief Checks whether a `VsmMarkedPages` debug texel holds a marked virtual page.
/// @param[in] packed Packed 32-bit texel.
/// @return True when `kVsmMarkedVisValidBit` is set.
[[nodiscard]] constexpr bool isVsmMarkedPageVisValid(const UInt32 packed) noexcept
{
    return (packed & kVsmMarkedVisValidBit) != 0u;
}

/// @brief Extracts virtual page X `[0..127]` from a packed `VsmMarkedPages` debug texel.
/// @param[in] packed Packed 32-bit texel.
/// @return Virtual page X coordinate.
[[nodiscard]] constexpr UInt32 unpackVsmMarkedPageX(const UInt32 packed) noexcept
{
    return packed & 0x7Fu;
}

/// @brief Extracts virtual page Y `[0..127]` from a packed `VsmMarkedPages` debug texel.
/// @param[in] packed Packed 32-bit texel.
/// @return Virtual page Y coordinate.
[[nodiscard]] constexpr UInt32 unpackVsmMarkedPageY(const UInt32 packed) noexcept
{
    return (packed >> 7u) & 0x7Fu;
}

/// @brief Extracts the selected clipmap or mip level `[0..15]` from a packed `VsmMarkedPages` debug texel.
/// @param[in] packed Packed 32-bit texel.
/// @return Clipmap or mip level.
[[nodiscard]] constexpr UInt32 unpackVsmMarkedPageLevel(const UInt32 packed) noexcept
{
    return (packed >> 14u) & 0xFu;
}

/// @brief Extracts the owning virtual shadow map index `[0..255]` from a packed `VsmMarkedPages` debug texel.
/// @param[in] packed Packed 32-bit texel.
/// @return Virtual shadow map index.
[[nodiscard]] constexpr UInt32 unpackVsmMarkedPageVsmId(const UInt32 packed) noexcept
{
    return (packed >> 18u) & 0xFFu;
}

/// @brief Selects the directional clipmap level matching a pixel's world-space derivative footprint.
/// @details Level `L` covers `2 * baseHalfExtent * 2^L` world units across `kVsmVirtualResolution` (`16384`) texels,
///          giving a level-0 texel size of `texel0 = (2 * baseHalfExtent) / 16384`. Selecting
///          `floor(log2(max(pixelFootprintWorld / texel0, 1)))` matches shadow texel size to the projected pixel
///          footprint (CPU mirror of `vsmSelectClipmapLevelFromFootprint` in `VirtualShadowMaps.hlsli`).
/// @param[in] pixelFootprintWorld World-space span of one screen pixel at the shaded surface.
/// @param[in] baseHalfExtent Level-0 clipmap world half-extent (clamped to `>= 0.5`).
/// @param[in] clipmapCount Number of active directional clipmap levels (`>= 1`).
/// @return Selected clipmap level in `[0 .. clipmapCount - 1]`.
[[nodiscard]] inline UInt32 selectVsmClipmapLevelFromFootprint(
    const Float32 pixelFootprintWorld, const Float32 baseHalfExtent, const UInt32 clipmapCount
) noexcept
{
    if (clipmapCount <= 1u)
    {
        return 0u;
    }
    const Float32 clampedExtent = gp::math::max(baseHalfExtent, 0.5f);
    const Float32 texelWorldSize0 = (2.0f * clampedExtent) / static_cast<Float32>(kVsmVirtualResolution);
    const Float32 ratio = gp::math::max(pixelFootprintWorld / texelWorldSize0, 1.0f);
    const Float32 logLevel = gp::math::floor(std::log2(ratio));
    const UInt32 level = (logLevel > 0.0f) ? static_cast<UInt32>(logLevel) : 0u;
    return (level < clipmapCount) ? level : (clipmapCount - 1u);
}

/// @brief Builds the `$Globals` uniform block for `VsmMarkPages.hlsl:mainCS`.
/// @param[in] invViewProj Inverse camera view-projection matrix (row-major CPU, packed column-major for GPU).
/// @param[in] cameraPosition World-space camera position `(x, y, z)`.
/// @param[in] baseClipmapHalfExtent Level-0 directional clipmap world half-extent.
/// @param[in] depthWidth Scene depth width in pixels.
/// @param[in] depthHeight Scene depth height in pixels.
/// @param[in] clipmapCount Number of active directional clipmaps (`[0..kVsmMaxClipmapLevels]`).
/// @param[in] totalVsmCount Total active virtual shadow maps (clipmaps + local lights).
/// @return Populated `VsmMarkPagesParams`.
[[nodiscard]] GP_RENDERER_API VsmMarkPagesParams makeVsmMarkPagesParams(
    const math::Matrix4x4F& invViewProj,
    const Float32 cameraPosition[3],
    Float32 baseClipmapHalfExtent,
    UInt32 depthWidth,
    UInt32 depthHeight,
    UInt32 clipmapCount,
    UInt32 totalVsmCount
) noexcept;

/// @brief World half-extent of the finest directional clipmap level.
/// @param[in] shadowMaxDistance World distance the cascaded shadow maps cover.
/// @return Half-extent in world units, at least 4.
[[nodiscard]] inline Float32 getVsmBaseHalfExtent(const Float32 shadowMaxDistance) noexcept
{
    return gp::math::max(shadowMaxDistance * 0.25f, 4.0f);
}

/// @brief Identifies the block of `kVsmPageBlockDim` x `kVsmPageBlockDim` pages that holds a page.
/// @param[in] vsmId Virtual shadow map index.
/// @param[in] pageX Virtual page X coordinate.
/// @param[in] pageY Virtual page Y coordinate.
/// @return Key shared by the pages of one block only.
[[nodiscard]] constexpr UInt32 getVsmPageBlockKey(const UInt32 vsmId, const UInt32 pageX, const UInt32 pageY) noexcept
{
    return (vsmId << 16u) | ((pageY / kVsmPageBlockDim) << 8u) | (pageX / kVsmPageBlockDim);
}

/// @brief Chooses the pages to keep and to draw this frame from the pages the GPU asked for.
/// @details Pages that need no drawing, or hold a moved object, come first and are all taken: touching them keeps them
///          in the pool. Missing and invalidated pages follow, coarsest level first, from up to `maxNewBlocks` blocks
///          (`kVsmPageBlockDim`), so a surface whose fine page has to wait already has a coarse one to read.
/// @param[in] pool Page pool that owns the page tables.
/// @param[in] markedPages Packed pages (`packVsmMarkedPageVis`) of the latest GPU feedback.
/// @param[in] clipmapCount Directional clipmap levels, which use the first virtual map ids.
/// @param[in] maxNewBlocks Most blocks of missing and invalidated pages to draw this frame.
/// @param[out] outPages Receives the chosen pages, at most as many as the pool holds.
GP_RENDERER_API void selectVsmPagesForFrame(
    const VsmPhysicalPagePool& pool,
    gp::ConstVectorView<UInt32> markedPages,
    UInt32 clipmapCount,
    UInt32 maxNewBlocks,
    gp::Vector<VsmPageCoord>& outPages
) noexcept;

/// @brief Picks the level bias that makes the requested pages fit the pool.
/// @details One level coarser needs about a quarter of the pages, so the bias only drops when four times the pages fit.
/// @param[in] levelBias Current bias.
/// @param[in] markedPageCount Pages the GPU asked for with that bias.
/// @param[in] poolPageCount Pages the pool holds.
/// @return New bias, at most one step away.
[[nodiscard]] constexpr UInt32
    updateVsmLevelBias(const UInt32 levelBias, const UInt32 markedPageCount, const UInt32 poolPageCount) noexcept
{
    if (markedPageCount > poolPageCount)
    {
        return (levelBias + 1u < kVsmMaxClipmapLevels) ? levelBias + 1u : levelBias;
    }
    return ((levelBias > 0u) && (markedPageCount <= poolPageCount / 4u)) ? levelBias - 1u : levelBias;
}

}   // namespace gp::renderer
