// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU records of the cluster DAG traversal. Mirrors `rendercore/public/culling/CullingTypes.hpp` byte for byte;
// change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/culling/CullingTypes.hlsli"`.

#pragma once

/// Per-instance record the traversal reads for every node of that instance (16 bytes).
struct ClusterDagInstanceRecord
{
    uint instanceIndex;             // GPU Scene slot of section 0 (`gWorldFromLocal[instanceIndex]`).
    uint rootNodeIndex;             // Global index of the instance's root `ClusterHierarchyNode`.
    uint materialIndex;             // Base material table index added to `Meshlet::materialSlot`.
    uint reserved;                  // Low 16 bits: mesh section count (draw slots `instanceIndex + section`).
};

/// One queued BVH node for one view (12 bytes). Everything per instance is read once from the instance record and
/// everything per view from the `PackedView` list, so the queues carry only the three indices that differ per node.
struct ClusterDagQueueItem
{
    uint dagInstanceIndex;   // Index into the `ClusterDagInstanceRecord` list.
    uint nodeIndex;          // Global `ClusterHierarchyNode` index.
    uint viewIndex;          // Index into the `PackedView` list the node is tested against.
};

/// One Pass-1 Hi-Z-occluded cluster queued for Pass-2 re-testing (16 bytes).
struct ClusterDagOccludedCluster
{
    uint dagInstanceIndex;   // Index into the `ClusterDagInstanceRecord` list.
    uint clusterIndex;       // Global `Meshlet` index inside `GeometryPool`.
    uint viewIndex;          // Index into the `PackedView` list the cluster is tested against.
    uint packedFlags;        // Low 4 bits: LOD level; bit 8: 1 if the cluster lives in a streamed page.
};
