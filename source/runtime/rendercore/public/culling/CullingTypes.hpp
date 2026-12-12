// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Per-instance record the cluster DAG traversal reads for every node of that instance (16 bytes, std430).
/// @details Mirrors `ClusterDagInstanceRecord` in `/Engine/RenderCore/culling/CullingTypes.hlsli`.
struct ClusterDagInstanceRecord
{
public:
    UInt32 instanceIndex{ 0u };   ///< GPU Scene slot of section 0 (`gWorldFromLocal[instanceIndex]`).
    UInt32 rootNodeIndex{ 0u };   ///< Global index of the instance's root `ClusterHierarchyNode`.
    UInt32 materialIndex{ 0u };   ///< Base material table index added to `Meshlet::materialSlot`.
    UInt32 reserved{ 0u };        ///< Low 16 bits: mesh section count (draw slots `instanceIndex + section`).
};

/// @brief One queued BVH node of the cluster DAG traversal (8 bytes, std430).
/// @details Everything per instance (transform slot, material, sections) is read once from the instance record, so
///          the queues carry only the two indices that differ per node. Mirrors `ClusterDagQueueItem` in
///          `/Engine/RenderCore/culling/CullingTypes.hlsli`.
struct ClusterDagQueueItem
{
public:
    UInt32 dagInstanceIndex{ 0u };   ///< Index into the `ClusterDagInstanceRecord` list.
    UInt32 nodeIndex{ 0u };          ///< Global `ClusterHierarchyNode` index.
};

static_assert(sizeof(ClusterDagInstanceRecord) == 16u, "ClusterDagInstanceRecord must match CullingTypes.hlsli.");
static_assert(offsetof(ClusterDagInstanceRecord, reserved) == 12u);
static_assert(sizeof(ClusterDagQueueItem) == 8u, "ClusterDagQueueItem must match CullingTypes.hlsli.");
static_assert(offsetof(ClusterDagQueueItem, nodeIndex) == 4u);
static_assert(std::is_trivially_copyable_v<ClusterDagInstanceRecord>);
static_assert(std::is_trivially_copyable_v<ClusterDagQueueItem>);

}   // namespace gp::rendercore
