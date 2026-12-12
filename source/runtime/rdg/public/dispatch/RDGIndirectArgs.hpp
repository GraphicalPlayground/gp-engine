// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandTypes.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGGroupCount.hpp"

namespace gp::rdg
{

/// @brief Bytes of one indirect dispatch argument record (`{ groupsX, groupsY, groupsZ }`).
inline constexpr gp::UInt32 kDispatchIndirectArgsBytes =
    static_cast<gp::UInt32>(sizeof(rhi::command::DispatchIndirectParameters));

static_assert(kDispatchIndirectArgsBytes == 3u * sizeof(gp::UInt32), "Indirect dispatch args must be 3 tight UInt32s.");

/// @brief Builds the indirect dispatch record of a 1D workload, wrapped into Y past `kMaxDispatchGroupsPerDimension`.
/// @details CPU side of the indirect-args setup: use it to seed or reset an indirect-args buffer (for example an
///          empty `{ 0, 1, 1 }` record before a GPU producer appends work). The GPU side, a pass turning a GPU counter
///          into this record, is added with its first consumer.
/// @param[in] threadCount Threads to cover.
/// @param[in] groupSize Threads per group; must be non-zero.
/// @return Record holding `computeGroupCountWrapped(threadCount, groupSize)`.
[[nodiscard]] constexpr rhi::command::DispatchIndirectParameters
    makeDispatchIndirectArgs1D(const gp::UInt32 threadCount, const gp::UInt32 groupSize) noexcept
{
    const RDGGroupCount grid = computeGroupCountWrapped(threadCount, groupSize);
    rhi::command::DispatchIndirectParameters args{};
    args.threadGroupCountX = grid.x;
    args.threadGroupCountY = grid.y;
    args.threadGroupCountZ = grid.z;
    return args;
}

}   // namespace gp::rdg
