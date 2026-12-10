// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "templates/Enums.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief BVH levels one `traverseNodeCS` dispatch walks in groupshared memory before it spills to a global queue.
/// @details With the 4-wide BVH, one input node grows to at most 1 + 4 + 16 visited nodes and 64 spilled children, so
///          one 64-lane group owns one input node for 3 levels.
inline constexpr UInt32 kClusterDagLevelsPerDispatch = 3u;

/// @brief Per-dispatch behavior bits passed in `ClusterDagTraverseParams::queueLimits[2]` (`ClusterDagQueue.hlsli`).
enum class ClusterDagDispatchFlags : UInt32
{
    None = 0u,
    InstanceInput = 1u << 0u,   ///< Input nodes are the instance roots (`gDagInstances`), not a node queue.
    LastDispatch = 1u << 1u     ///< Nothing reads the output queue: the frontier draws the root group instead.
};

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::ClusterDagDispatchFlags);

namespace gp::renderer
{

/// @brief Node lists a traversal dispatch reads or writes.
enum class ClusterDagNodeList : UInt8
{
    Instances,       ///< `ClusterDagInstanceRecord` list; args written by `seedCS`.
    OccludedNodes,   ///< Nodes pass 1 found Hi-Z occluded; args written by pass 1.
    QueueA,          ///< Ping-pong node queue written by even dispatches.
    QueueB           ///< Ping-pong node queue written by odd dispatches.
};

/// @brief Buffers one traversal dispatch binds, decided on the CPU before recording.
/// @details The output args are always level args `dispatchIndex`. A queue input reads level args
///          `dispatchIndex - 1`; the first dispatch reads the args of its source list.
struct ClusterDagDispatchStep
{
public:
    ClusterDagNodeList input{ ClusterDagNodeList::Instances };        ///< Nodes expanded by this dispatch.
    ClusterDagNodeList output{ ClusterDagNodeList::QueueA };          ///< Queue that receives the spilled frontier.
    ClusterDagDispatchFlags flags{ ClusterDagDispatchFlags::None };   ///< Shader behavior bits.
};

/// @brief Returns how many level-batched dispatches cover a BVH of `maxDepth` levels.
/// @param[in] maxDepth Deepest BVH level count to support (root counts as one level).
/// @return `ceil(maxDepth / kClusterDagLevelsPerDispatch)`; 0 when `maxDepth` is 0.
[[nodiscard]] constexpr UInt32 getClusterDagDispatchCount(const UInt32 maxDepth) noexcept
{
    return math::divideAndRoundUp(maxDepth, kClusterDagLevelsPerDispatch);
}

/// @brief Dispatches recorded per traversal (pass 1, pass 2 and every shadow cascade).
inline constexpr UInt32 kClusterDagTraverseDispatchCount = getClusterDagDispatchCount(kClusterDagMaxBfsDepth);

/// @brief Plans the buffers and flags of one dispatch of a traversal.
/// @details Dispatch 0 reads `source`; each later dispatch reads the queue the previous one wrote. Outputs alternate
///          `QueueA` / `QueueB`, so no queue is read and written by the same dispatch.
/// @param[in] dispatchIndex Dispatch index in `[0, dispatchCount)`.
/// @param[in] dispatchCount Total dispatches of the traversal (at least 1).
/// @param[in] source `Instances` (pass 1, shadows) or `OccludedNodes` (pass 2).
/// @return The dispatch step.
[[nodiscard]] constexpr ClusterDagDispatchStep planClusterDagDispatch(
    const UInt32 dispatchIndex, const UInt32 dispatchCount, const ClusterDagNodeList source
) noexcept
{
    const bool isEven = (dispatchIndex % 2u) == 0u;
    ClusterDagDispatchStep step{};
    step.output = isEven ? ClusterDagNodeList::QueueA : ClusterDagNodeList::QueueB;
    step.input = (dispatchIndex == 0u) ? source : (isEven ? ClusterDagNodeList::QueueB : ClusterDagNodeList::QueueA);
    if (step.input == ClusterDagNodeList::Instances)
    {
        step.flags = step.flags | ClusterDagDispatchFlags::InstanceInput;
    }
    if (dispatchIndex + 1u >= dispatchCount)
    {
        step.flags = step.flags | ClusterDagDispatchFlags::LastDispatch;
    }
    return step;
}

/// @brief Returns true when `list` is one of the two ping-pong queues.
/// @param[in] list Node list.
/// @return True for `QueueA` and `QueueB`.
[[nodiscard]] constexpr bool isClusterDagQueue(const ClusterDagNodeList list) noexcept
{
    return list == ClusterDagNodeList::QueueA || list == ClusterDagNodeList::QueueB;
}

static_assert(std::is_trivially_copyable_v<ClusterDagDispatchStep>);

}   // namespace gp::renderer
