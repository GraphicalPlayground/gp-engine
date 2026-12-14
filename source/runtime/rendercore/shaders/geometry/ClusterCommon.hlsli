// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The visible cluster record every cluster pass shares: culling and DAG traversal write it, the hardware and software
// rasterizers, the visibility-buffer resolve, shading, and the debug views read it. Mirrors
// `rendercore/public/geometry/VisibleCluster.hpp` byte for byte; change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"`.

#pragma once

// `VisibleCluster::flags` bits. The low 16 bits hold the cluster's `MeshletFlags` (`GP_MESHLET_FLAG_*`); the runtime
// bits above them are written by culling and DAG traversal (mirrors `kVisibleClusterFlag*` in `VisibleCluster.hpp`).
#define GP_VISIBLE_CLUSTER_FLAG_SW_RASTER (1u << 16u)   // Routed to the compute software rasterizer.
#define GP_VISIBLE_CLUSTER_FLAG_PAGED     (1u << 17u)   // Geometry is decoded from the streaming page pool.
#define GP_VISIBLE_CLUSTER_LOD_SHIFT      20u           // DAG LOD level, 4 bits (debug views).
#define GP_VISIBLE_CLUSTER_LOD_MASK       0xFu
#define GP_VISIBLE_CLUSTER_VIEW_SHIFT     24u           // `PackedView` index of a multi-view traversal, 8 bits.
#define GP_VISIBLE_CLUSTER_VIEW_MASK      0xFFu

/// One cluster that survived culling this frame (16 bytes, std430).
struct VisibleCluster
{
    uint instanceIndex;   // GPU Scene draw slot (`gWorldFromLocal[instanceIndex]`, one per mesh section).
    uint meshletIndex;    // Global `Meshlet` index in the geometry pool.
    uint materialIndex;   // Resolved global material table index.
    uint flags;           // `GP_VISIBLE_CLUSTER_*` bits over the cooked `MeshletFlags`.
};

/// Returns the DAG LOD level packed into `flags` (0 for clusters that did not come from DAG traversal).
uint getVisibleClusterLodLevel(uint flags)
{
    return (flags >> GP_VISIBLE_CLUSTER_LOD_SHIFT) & GP_VISIBLE_CLUSTER_LOD_MASK;
}

/// Returns the `PackedView` index packed into `flags` (0 for clusters of a single-view cull).
uint getVisibleClusterViewIndex(uint flags)
{
    return (flags >> GP_VISIBLE_CLUSTER_VIEW_SHIFT) & GP_VISIBLE_CLUSTER_VIEW_MASK;
}

/// Reads one byte of the meshlet triangle stream (3 local vertex indices per triangle, one byte each). A
/// `ByteAddressBuffer` loads 4-byte words, so the byte is shifted out of its aligned word.
uint loadMeshletTriangleByte(ByteAddressBuffer meshletTriangles, uint byteOffset)
{
    const uint word = meshletTriangles.Load(byteOffset & ~3u);
    return (word >> ((byteOffset & 3u) * 8u)) & 0xFFu;
}
