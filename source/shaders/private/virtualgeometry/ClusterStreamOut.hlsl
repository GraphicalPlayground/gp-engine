// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual geometry ray tracing stream-out: unpacks the clusters of a mesh's ray tracing cut into plain 32-bit indices.
//
// The cut is picked on the CPU (`ClusterRayTracing`), which also knows every cluster's triangle count, so it sizes the
// output and the BLAS build without a GPU readback. One workgroup per cluster, one thread per triangle: each corner's
// 8-bit local index goes through the mesh's vertex remap to a mesh-local vertex id, the same ids the raster pulls, so
// the BLAS and the hit shaders read the LOD 0 vertex streams. Each triangle also writes an auxiliary record
// (cluster, triangle) so a hit's `PrimitiveIndex()` maps back to its source cluster.
//
// With hardware cluster operations (`uStreamOutParams.y`), each group also writes its cluster's CLAS build record into
// the work buffer: the CLAS reads the cluster's 8-bit local triangles in place, and its positions gathered to float3
// (the hardware cannot read the vertex remap). The record's `clusterId` is the cluster's first triangle in its
// section's segment, so `clusterId + PrimitiveIndex()` is the same segment triangle the `Index32` path reports.

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/geometry/ClusterRayTracingLayouts.hlsli"

uint4 uStreamOutParams;   // x: job count, y: 1 = write CLAS build records.
uint4 uClasAddresses;     // xy: `MeshletTriangle` arena address, zw: work buffer address (lo, hi).
uint4 uClasLayout;        // x: first CLAS record byte in the work buffer, y: first gathered position byte.

[[vk::binding(1)]] StructuredBuffer<ClusterStreamOutJob> gJobs;
[[vk::binding(2)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(3)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(4)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(5)]] RWByteAddressBuffer gOutIndices;
[[vk::binding(6)]] RWByteAddressBuffer gOutAux;
[[vk::binding(7)]] ByteAddressBuffer gPositions;   // `GeometryArena::Position` (float3).
[[vk::binding(8)]] RWByteAddressBuffer gWork;      // CLAS records and gathered positions.

/// Adds a byte offset to a 64-bit address held as (lo, hi).
uint2 offsetAddress(uint2 address, uint offset)
{
    const uint lo = address.x + offset;
    return uint2(lo, address.y + (lo < address.x ? 1u : 0u));
}

/// Gathers the cluster's positions and writes its 64-byte CLAS build record (`RayTracingClusterTriangleDesc`).
void writeClasRecord(uint jobIndex, ClusterStreamOutJob job, Meshlet m, uint thread)
{
    const uint vertexCount = getMeshletVertexCount(m);
    const uint positionBytes = uClasLayout.y + jobIndex * GP_CLUSTER_STREAM_OUT_CLAS_POSITION_BYTES;
    if (thread < vertexCount)
    {
        const uint meshVertex = gMeshletVertices.Load((job.meshletVertexBase + m.vertexOffset + thread) * 4u);
        gWork.Store3(positionBytes + thread * 12u, gPositions.Load3((job.positionBase + meshVertex) * 12u));
    }
    if (thread != 0u)
    {
        return;
    }
    const uint recordBytes = uClasLayout.x + jobIndex * 64u;
    const uint2 indexAddress = offsetAddress(uClasAddresses.xy, job.meshletTriangleByteBase + m.triangleOffset);
    const uint2 vertexAddress = offsetAddress(uClasAddresses.zw, positionBytes);
    // triangleCount (bits 0-8), vertexCount (9-17), 8-bit indices (indexType 1 at bit 24); opaque geometry (4 << 29).
    gWork.Store4(
        recordBytes,
        uint4(job.clusterId, 0u, getMeshletTriangleCount(m) | (vertexCount << 9u) | (1u << 24u), job.geometryIndex | (4u << 29u))
    );
    // Strides: 1-byte indices, 12-byte positions; then the index and vertex addresses.
    gWork.Store4(recordBytes + 16u, uint4(1u | (12u << 16u), 0u, indexAddress.x, indexAddress.y));
    gWork.Store4(recordBytes + 32u, uint4(vertexAddress.x, vertexAddress.y, 0u, 0u));
    gWork.Store4(recordBytes + 48u, uint4(0u, 0u, 0u, 0u));
}

[numthreads(GP_CLUSTER_STREAM_OUT_GROUP_SIZE, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint triIndex : SV_GroupIndex)
{
    if (groupId.x >= uStreamOutParams.x)
    {
        return;
    }
    const ClusterStreamOutJob job = gJobs[groupId.x];
    const Meshlet m = gMeshlets[job.clusterIndex];
    if (uStreamOutParams.y != 0u)
    {
        writeClasRecord(groupId.x, job, m, triIndex);
    }
    if (triIndex >= getMeshletTriangleCount(m))
    {
        return;
    }

    const uint firstIndex = job.outIndexOffset + triIndex * 3u;
    [unroll]
    for (uint corner = 0u; corner < 3u; ++corner)
    {
        const uint localVertex =
            loadMeshletTriangleByte(gMeshletTriangles, job.meshletTriangleByteBase + m.triangleOffset + triIndex * 3u + corner);
        const uint meshVertex = gMeshletVertices.Load((job.meshletVertexBase + m.vertexOffset + localVertex) * 4u);
        gOutIndices.Store((firstIndex + corner) * 4u, meshVertex);
    }
    gOutAux.Store(getClusterRayTracingAuxSlot(firstIndex) * 4u, packClusterRayTracingAux(job.clusterIndex, triIndex));
}
