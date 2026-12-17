// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Stream-out records of the virtual geometry ray tracing cut. Mirrors
// `rendercore/public/geometry/ClusterRayTracingLayouts.hpp` byte for byte; change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/geometry/ClusterRayTracingLayouts.hlsli"`.

#pragma once

#define GP_CLUSTER_STREAM_OUT_GROUP_SIZE   128u
#define GP_CLUSTER_RT_AUX_TRIANGLE_BITS    8u
#define GP_CLUSTER_STREAM_OUT_CLAS_POSITION_BYTES 768u   // 64 float3 positions per CLAS.

/// One cluster to unpack into 32-bit ray tracing indices (32 bytes, std430).
struct ClusterStreamOutJob
{
    uint clusterIndex;              // `GeometryArena::Meshlet` element of the cluster.
    uint outIndexOffset;            // First `Index32` element written.
    uint meshletVertexBase;         // Mesh's first `MeshletVertex` element.
    uint meshletTriangleByteBase;   // Mesh's first `MeshletTriangle` byte.
    uint positionBase;              // `GeometryArena::Position` element of mesh-local vertex 0.
    uint clusterId;                 // CLAS id: the cluster's first triangle in its section's segment.
    uint geometryIndex;             // CLAS geometry index: the cluster's LOD 0 section.
    uint reserved;
};

/// Auxiliary-table slot of the triangle whose first index is `indexElement` (unique: cut ranges never overlap).
uint getClusterRayTracingAuxSlot(uint indexElement)
{
    return indexElement / 3u;
}

/// Packs a ray tracing triangle's source cluster and its triangle index in that cluster.
uint packClusterRayTracingAux(uint clusterIndex, uint triangleIndex)
{
    return (clusterIndex << GP_CLUSTER_RT_AUX_TRIANGLE_BITS) |
           (triangleIndex & ((1u << GP_CLUSTER_RT_AUX_TRIANGLE_BITS) - 1u));
}

/// Unpacks the `GeometryArena::Meshlet` cluster of an auxiliary record.
uint getClusterRayTracingAuxCluster(uint record)
{
    return record >> GP_CLUSTER_RT_AUX_TRIANGLE_BITS;
}

/// Unpacks the triangle index inside its cluster of an auxiliary record.
uint getClusterRayTracingAuxTriangle(uint record)
{
    return record & ((1u << GP_CLUSTER_RT_AUX_TRIANGLE_BITS) - 1u);
}
