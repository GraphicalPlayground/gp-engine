// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "geometry/Meshlet.hpp"
#include <cstddef>

namespace gp::rendercore
{

/// @brief Threads per `ClusterStreamOut.hlsl` workgroup: one per triangle of the largest cluster.
inline constexpr UInt32 kClusterStreamOutGroupSize = 128u;

/// @brief Low bits of a ray tracing auxiliary record that hold the triangle index inside its cluster.
inline constexpr UInt32 kClusterRayTracingAuxTriangleBits = 8u;

/// @brief Most `Meshlet` arena index an auxiliary record can name (`32 - kClusterRayTracingAuxTriangleBits` bits).
inline constexpr UInt32 kClusterRayTracingAuxMaxCluster = (1u << (32u - kClusterRayTracingAuxTriangleBits)) - 1u;

/// @brief One cluster `ClusterStreamOut.hlsl` unpacks into ray tracing indices (32 bytes, std430).
/// @details The shader reads `Meshlet[clusterIndex]`, maps each 8-bit local corner through the mesh's vertex remap to a
///          mesh-local vertex id, and writes `3 * triangleCount` 32-bit indices from `outIndexOffset` in the
///          `GeometryArena::Index32` buffer, plus one auxiliary record per triangle. With hardware cluster operations
///          it also gathers the cluster's positions and writes its CLAS build record, tagged `clusterId` and
///          `geometryIndex`.
struct ClusterStreamOutJobGpu
{
    UInt32 clusterIndex{ 0u };              ///< `GeometryArena::Meshlet` element of the cluster.
    UInt32 outIndexOffset{ 0u };            ///< First `Index32` element written.
    UInt32 meshletVertexBase{ 0u };         ///< Mesh's first `MeshletVertex` element (`MeshStreamTable`).
    UInt32 meshletTriangleByteBase{ 0u };   ///< Mesh's first `MeshletTriangle` byte (`MeshStreamTable`).
    UInt32 positionBase{ 0u };              ///< `GeometryArena::Position` element of mesh-local vertex 0.
    UInt32 clusterId{ 0u };                 ///< CLAS id: the cluster's first triangle in its section's segment.
    UInt32 geometryIndex{ 0u };             ///< CLAS geometry index: the cluster's LOD 0 section.
    UInt32 reserved{ 0u };                  ///< Keeps the record 32 bytes.
};

static_assert(sizeof(ClusterStreamOutJobGpu) == 32u, "ClusterStreamOutJobGpu must be 32 bytes.");
static_assert(offsetof(ClusterStreamOutJobGpu, outIndexOffset) == 4u);
static_assert(offsetof(ClusterStreamOutJobGpu, meshletVertexBase) == 8u);
static_assert(offsetof(ClusterStreamOutJobGpu, meshletTriangleByteBase) == 12u);
static_assert(offsetof(ClusterStreamOutJobGpu, positionBase) == 16u);
static_assert(offsetof(ClusterStreamOutJobGpu, clusterId) == 20u);
static_assert(offsetof(ClusterStreamOutJobGpu, geometryIndex) == 24u);
/// @brief Bytes of one cluster's gathered `Float32x3` positions in the CLAS work buffer.
inline constexpr UInt32 kClusterStreamOutClasPositionBytes = kMaxMeshletVertices * 12u;

static_assert(kMaxMeshletTriangles <= kClusterStreamOutGroupSize, "One thread per cluster triangle.");
static_assert(kMaxMeshletVertices <= kClusterStreamOutGroupSize, "One thread per cluster vertex.");
static_assert(kClusterStreamOutClasPositionBytes == 768u, "Mirror GP_CLUSTER_STREAM_OUT_CLAS_POSITION_BYTES.");
static_assert(kMaxMeshletTriangles < (1u << kClusterRayTracingAuxTriangleBits), "Triangle index must fit its bits.");

/// @brief Returns the auxiliary-table slot of the triangle whose first index is `indexElement`.
/// @details Cut ranges never overlap, so `indexElement / 3` is unique per triangle across every range in the arena.
/// @param[in] indexElement `Index32` element of the triangle's first corner.
/// @return Slot in the auxiliary table (`UInt32` records).
[[nodiscard]] constexpr UInt32 getClusterRayTracingAuxSlot(const UInt32 indexElement) noexcept
{
    return indexElement / 3u;
}

/// @brief Packs the source of one ray tracing triangle: the cluster it came from and its index in that cluster.
/// @param[in] clusterIndex `GeometryArena::Meshlet` element, at most `kClusterRayTracingAuxMaxCluster`.
/// @param[in] triangleIndex Triangle inside the cluster.
/// @return Packed record (`clusterIndex << 8 | triangleIndex`).
[[nodiscard]] constexpr UInt32 packClusterRayTracingAux(const UInt32 clusterIndex, const UInt32 triangleIndex) noexcept
{
    return (clusterIndex << kClusterRayTracingAuxTriangleBits) |
           (triangleIndex & ((1u << kClusterRayTracingAuxTriangleBits) - 1u));
}

}   // namespace gp::rendercore
