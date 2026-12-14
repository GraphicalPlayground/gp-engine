// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::rdg
{

/// @brief Largest thread group count of one dispatch dimension every supported GPU accepts.
/// @details Vulkan guarantees `maxComputeWorkGroupCount[i] >= 65535`; a 1D workload with more groups than this must be
///          folded into a 2D grid (see `computeGroupCountWrapped`).
inline constexpr gp::UInt32 kMaxDispatchGroupsPerDimension = 65535u;

/// @brief Thread group grid of one compute dispatch (`dispatchComputeShader(x, y, z)`).
struct RDGGroupCount
{
    gp::UInt32 x{ 0u };   ///< Groups along X.
    gp::UInt32 y{ 1u };   ///< Groups along Y.
    gp::UInt32 z{ 1u };   ///< Groups along Z.

    /// @brief Default memberwise equality comparison.
    /// @param[in] rhs Grid to compare against.
    /// @return True when all three counts match.
    [[nodiscard]] constexpr bool operator==(const RDGGroupCount& rhs) const noexcept = default;
};

/// @brief Computes how many groups of `groupSize` threads cover `threadCount` threads.
/// @details Uses `q + (r != 0)` instead of `(n + size - 1) / size`, so `threadCount` near `UInt32` max cannot overflow.
/// @param[in] threadCount Threads to cover.
/// @param[in] groupSize Threads per group; must be non-zero.
/// @return `ceil(threadCount / groupSize)`, or `0` when `groupSize` is zero.
[[nodiscard]] constexpr gp::UInt32 computeGroupCount(const gp::UInt32 threadCount, const gp::UInt32 groupSize) noexcept
{
    if (groupSize == 0u)
    {
        return 0u;
    }
    return threadCount / groupSize + ((threadCount % groupSize) != 0u ? 1u : 0u);
}

/// @brief Folds a 1D workload into an `X * Y` grid whose X never exceeds `kMaxDispatchGroupsPerDimension`.
/// @details `X = min(groups, 65535)` and `Y = ceil(groups / 65535)`. The `X * Y - groups` trailing groups are padding:
///          the shader rebuilds its linear group index with `getWrappedGroupIndex` and returns early when that index
///          is not below `groups`. Zero threads give `{ 0, 1, 1 }`, an empty dispatch.
/// @note A grid holds at most `65535^2` groups; `threadCount` is a `UInt32`, so only `groupSize == 1` with more than
///       `4,294,836,225` threads would exceed it.
/// @param[in] threadCount Threads to cover.
/// @param[in] groupSize Threads per group; must be non-zero.
/// @return Wrapped group grid (`z` is always `1`).
[[nodiscard]] constexpr RDGGroupCount
    computeGroupCountWrapped(const gp::UInt32 threadCount, const gp::UInt32 groupSize) noexcept
{
    const gp::UInt32 groupCount = computeGroupCount(threadCount, groupSize);
    RDGGroupCount grid{};
    grid.x = (groupCount < kMaxDispatchGroupsPerDimension) ? groupCount : kMaxDispatchGroupsPerDimension;
    grid.y = (groupCount == 0u) ? 1u : computeGroupCount(groupCount, kMaxDispatchGroupsPerDimension);
    return grid;
}

/// @brief Rebuilds the linear group index of a group dispatched by a `computeGroupCountWrapped` grid.
/// @details CPU mirror of the shader-side unwrap `SV_GroupID.y * 65535 + SV_GroupID.x`.
/// @param[in] groupX `SV_GroupID.x`.
/// @param[in] groupY `SV_GroupID.y`.
/// @return Linear group index; the group is padding when it is not below the workload's group count.
[[nodiscard]] constexpr gp::UInt32 getWrappedGroupIndex(const gp::UInt32 groupX, const gp::UInt32 groupY) noexcept
{
    return groupY * kMaxDispatchGroupsPerDimension + groupX;
}

}   // namespace gp::rdg
