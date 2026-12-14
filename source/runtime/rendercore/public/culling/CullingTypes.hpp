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

/// @brief One queued BVH node of the cluster DAG traversal, for one view (12 bytes, std430).
/// @details Everything per instance (transform slot, material, sections) is read once from the instance record and
///          everything per view (matrices, LOD scale, Hi-Z) from the `PackedView` list, so the queues carry only the
///          three indices that differ per node. One traversal walks the same instance once per view it is seeded for.
///          Mirrors `ClusterDagQueueItem` in `/Engine/RenderCore/culling/CullingTypes.hlsli`.
struct ClusterDagQueueItem
{
public:
    UInt32 dagInstanceIndex{ 0u };   ///< Index into the `ClusterDagInstanceRecord` list.
    UInt32 nodeIndex{ 0u };          ///< Global `ClusterHierarchyNode` index.
    UInt32 viewIndex{ 0u };          ///< Index into the `PackedView` list the node is tested against.
};

/// @brief One Pass-1 Hi-Z-occluded cluster queued for Pass-2 re-testing (16 bytes, std430).
/// @details Written by `traverseNodeCS` during Pass 1 when a cut-selected cluster passes frustum, normal-cone, and
///          subpixel tests but is hidden behind the previous frame's Hi-Z. Consumed by `retestOccludedClustersCS`
///          during Pass 2 against the current frame's Pass-1 Hi-Z. Mirrors `ClusterDagOccludedCluster` in
///          `/Engine/RenderCore/culling/CullingTypes.hlsli`.
struct ClusterDagOccludedCluster
{
public:
    UInt32 dagInstanceIndex{ 0u };   ///< Index into the `ClusterDagInstanceRecord` list.
    UInt32 clusterIndex{ 0u };       ///< Global `Meshlet` index inside `GeometryPool`.
    UInt32 viewIndex{ 0u };          ///< Index into the `PackedView` list the cluster is tested against.
    UInt32 packedFlags{ 0u };        ///< Low 4 bits: LOD level; bit 8: `1` if the cluster lives in a streamed page.
};

static_assert(sizeof(ClusterDagInstanceRecord) == 16u, "ClusterDagInstanceRecord must match CullingTypes.hlsli.");
static_assert(offsetof(ClusterDagInstanceRecord, reserved) == 12u);
static_assert(sizeof(ClusterDagQueueItem) == 12u, "ClusterDagQueueItem must match CullingTypes.hlsli.");
static_assert(offsetof(ClusterDagQueueItem, nodeIndex) == 4u);
static_assert(offsetof(ClusterDagQueueItem, viewIndex) == 8u);
static_assert(sizeof(ClusterDagOccludedCluster) == 16u, "ClusterDagOccludedCluster must match CullingTypes.hlsli.");
static_assert(offsetof(ClusterDagOccludedCluster, clusterIndex) == 4u);
static_assert(offsetof(ClusterDagOccludedCluster, viewIndex) == 8u);
static_assert(offsetof(ClusterDagOccludedCluster, packedFlags) == 12u);
static_assert(std::is_trivially_copyable_v<ClusterDagInstanceRecord>);
static_assert(std::is_trivially_copyable_v<ClusterDagQueueItem>);
static_assert(std::is_trivially_copyable_v<ClusterDagOccludedCluster>);

}   // namespace gp::rendercore
