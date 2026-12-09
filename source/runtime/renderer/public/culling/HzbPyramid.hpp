// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep

namespace gp::renderer
{

/// @brief Maximum mip count supported by the single-pass compute Hi-Z pyramid builder (`4096x4096` down to `1x1`).
inline constexpr gp::UInt32 kMaxHzbMipCount = 13u;

/// @brief Maximum mip-0 edge length in texels supported by the single-pass compute Hi-Z pyramid (`2^(13-1)`).
inline constexpr gp::UInt32 kMaxHzbExtent = 4096u;

/// @brief Mip-0 tile edge length in texels reduced by one `16x16` compute workgroup in phase 1 (`4x4` per thread).
inline constexpr gp::UInt32 kHzbSpdTileSize = 64u;

/// @brief Globally coherent bridge mip index written by every phase-1 workgroup and reduced to `1x1` by the last group.
inline constexpr gp::UInt32 kHzbSpdMidMip = 6u;

/// @brief `$Globals` uniform block layout consumed by `BuildHZB.hlsl`.
/// @details Packed as two 16-byte vectors to match DXC's default constant-buffer packing (`std140`/DX layout).
struct BuildHzbParams
{
    /// @brief `xy`: source `SceneDepth` dimensions in pixels; `zw`: Hi-Z mip-0 dimensions in texels.
    gp::Float32 sourceSize[4]{};

    /// @brief `x`: full mip count (`[1, kMaxHzbMipCount]`); `y`: total dispatched workgroups; `z`: `groupsX`; `w`:
    ///        `groupsY`.
    gp::UInt32 spdParams[4]{};
};

static_assert(sizeof(BuildHzbParams) == 32u, "BuildHzbParams must match BuildHZB.hlsl $Globals layout (32 bytes).");

/// @brief Computes the power-of-two Hi-Z mip-0 extent for one render axis.
/// @details Rounds down to the largest power of two `<= renderExtent` and clamps to `[1, kMaxHzbExtent]`. Power-of-two
///          mip-0 dimensions guarantee exact 2:1 reductions across the full mip chain down to `1x1` without odd-edge
///          truncation, while keeping the `SceneDepth -> mip 0` conservative footprint within `[1.0, 2.0)` texels/axis.
/// @param[in] renderExtent Source depth width or height in pixels.
/// @return Power-of-two Hi-Z mip-0 width or height in texels.
[[nodiscard]] constexpr gp::UInt32 computeHzbExtent(const gp::UInt32 renderExtent) noexcept
{
    if (renderExtent <= 1u)
    {
        return 1u;
    }
    if (renderExtent >= kMaxHzbExtent)
    {
        return kMaxHzbExtent;
    }

    gp::UInt32 v = renderExtent;
    v |= v >> 1u;
    v |= v >> 2u;
    v |= v >> 4u;
    v |= v >> 8u;
    v |= v >> 16u;
    return v - (v >> 1u);
}

/// @brief Computes the full mip count required to reduce `(hzbWidth, hzbHeight)` all the way down to `1x1`.
/// @param[in] hzbWidth Hi-Z mip-0 width in texels.
/// @param[in] hzbHeight Hi-Z mip-0 height in texels.
/// @return Total mip levels in `[1, kMaxHzbMipCount]`.
[[nodiscard]] constexpr gp::UInt32 computeHzbMipCount(const gp::UInt32 hzbWidth, const gp::UInt32 hzbHeight) noexcept
{
    gp::UInt32 maxExtent = (hzbWidth > hzbHeight) ? hzbWidth : hzbHeight;
    if (maxExtent <= 1u)
    {
        return 1u;
    }

    gp::UInt32 mipCount = 1u;
    while (maxExtent > 1u && mipCount < kMaxHzbMipCount)
    {
        maxExtent >>= 1u;
        ++mipCount;
    }
    return mipCount;
}

/// @brief Computes the extent of one mip level in a Hi-Z pyramid.
/// @param[in] baseExtent Hi-Z mip-0 width or height in texels.
/// @param[in] mipLevel Zero-based mip index.
/// @return Mip extent in texels (at least `1`).
[[nodiscard]] constexpr gp::UInt32 computeHzbMipExtent(const gp::UInt32 baseExtent, const gp::UInt32 mipLevel) noexcept
{
    if (mipLevel >= 32u)
    {
        return 1u;
    }
    const gp::UInt32 shifted = baseExtent >> mipLevel;
    return (shifted > 1u) ? shifted : 1u;
}

/// @brief Computes the single-pass downsample workgroup count along one axis.
/// @param[in] hzbExtent Hi-Z mip-0 width or height in texels.
/// @return Number of `64`-texel tiles covering `hzbExtent` (at least `1`).
[[nodiscard]] constexpr gp::UInt32 computeHzbDispatchGroups(const gp::UInt32 hzbExtent) noexcept
{
    const gp::UInt32 safeExtent = (hzbExtent > 0u) ? hzbExtent : 1u;
    return (safeExtent + kHzbSpdTileSize - 1u) / kHzbSpdTileSize;
}

/// @brief Computes the total number of workgroups dispatched by a single-pass Hi-Z build.
/// @param[in] hzbWidth Hi-Z mip-0 width in texels.
/// @param[in] hzbHeight Hi-Z mip-0 height in texels.
/// @return Product of X and Y dispatch group counts.
[[nodiscard]] constexpr gp::UInt32
    computeHzbWorkgroupCount(const gp::UInt32 hzbWidth, const gp::UInt32 hzbHeight) noexcept
{
    return computeHzbDispatchGroups(hzbWidth) * computeHzbDispatchGroups(hzbHeight);
}

/// @brief Packs the `BuildHZB.hlsl` uniform block for a given source depth and Hi-Z mip-0 extent.
/// @param[in] sourceWidth Source `SceneDepth` width in pixels.
/// @param[in] sourceHeight Source `SceneDepth` height in pixels.
/// @param[in] hzbWidth Power-of-two Hi-Z mip-0 width in texels.
/// @param[in] hzbHeight Power-of-two Hi-Z mip-0 height in texels.
/// @return Populated `BuildHzbParams` struct.
[[nodiscard]] constexpr BuildHzbParams makeBuildHzbParams(
    const gp::UInt32 sourceWidth, const gp::UInt32 sourceHeight, const gp::UInt32 hzbWidth, const gp::UInt32 hzbHeight
) noexcept
{
    const gp::UInt32 groupsX = computeHzbDispatchGroups(hzbWidth);
    const gp::UInt32 groupsY = computeHzbDispatchGroups(hzbHeight);
    BuildHzbParams params{};
    params.sourceSize[0] = static_cast<gp::Float32>((sourceWidth > 0u) ? sourceWidth : 1u);
    params.sourceSize[1] = static_cast<gp::Float32>((sourceHeight > 0u) ? sourceHeight : 1u);
    params.sourceSize[2] = static_cast<gp::Float32>((hzbWidth > 0u) ? hzbWidth : 1u);
    params.sourceSize[3] = static_cast<gp::Float32>((hzbHeight > 0u) ? hzbHeight : 1u);
    params.spdParams[0] = computeHzbMipCount(hzbWidth, hzbHeight);
    params.spdParams[1] = groupsX * groupsY;
    params.spdParams[2] = groupsX;
    params.spdParams[3] = groupsY;
    return params;
}

}   // namespace gp::renderer
