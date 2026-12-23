// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Bindless ray-hit attribute reconstruction & material evaluation (RND-1303):
//   - Given `(InstanceID, PrimitiveID, Barycentrics)` from `VK_KHR_ray_query` or a closest-hit shader:
//     1. Fetches triangle indices and vertex attributes (`Position`, `TangentFrame`, `UV0`) via 64-bit BDA from
//        `GeometryPool` (`GeometryPoolBda`, shared with Phase 9 `VisBufferResolve.hlsli`).
//     2. Interpolates world position, shading normal, tangent frame, and UV0 with identical math to Visibility Buffer
//        resolve.
//     3. Evaluates `GpuMaterial` and `BindlessTable` textures (`SampleLevel`) to produce albedo, normal, roughness,
//        metallic, AO, and emissive matching Phase 9 `VisBufferShade.hlsl`.

#ifndef GP_RAY_HIT_FETCH_HLSLI
#define GP_RAY_HIT_FETCH_HLSLI

#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"

static const uint kRayHitInvalidTextureIndex = 0xFFFFFFFFu;

#if GP_RT_CLUSTER_OPS
// `OpRayQueryGetIntersectionClusterIdNV` (`SPV_NV_cluster_acceleration_structure`): the committed hit's CLAS id, or -1
// when the hit BLAS was built from triangles. DXC has no intrinsic for it, so it is declared inline.
[[vk::ext_extension("SPV_NV_cluster_acceleration_structure")]]
[[vk::ext_capability(5437)]]
[[vk::ext_instruction(5345)]]
int rayQueryGetIntersectionClusterIdNV([[vk::ext_reference]] RayQuery<RAY_FLAG_FORCE_OPAQUE> q, int committed);

[[vk::ext_extension("SPV_NV_cluster_acceleration_structure")]]
[[vk::ext_capability(5437)]]
[[vk::ext_instruction(5345)]]
int rayQueryGetIntersectionClusterIdNV([[vk::ext_reference]] RayQuery<RAY_FLAG_NONE> q, int committed);
#endif

/// Committed hit's triangle in its BLAS geometry, as `reconstructRayHitSurfaceBda` reads it from `Index32`.
/// A cluster BLAS reports the triangle inside its CLAS; the CLAS id is the cluster's first triangle in the geometry
/// (`ClusterStreamOut.hlsl`), so the sum is the triangle the streamed indices hold.
uint getCommittedRayHitPrimitiveIndex(RayQuery<RAY_FLAG_FORCE_OPAQUE> q)
{
#if GP_RT_CLUSTER_OPS
    const int clusterId = rayQueryGetIntersectionClusterIdNV(q, 1);
    return q.CommittedPrimitiveIndex() + (clusterId >= 0 ? uint(clusterId) : 0u);
#else
    return q.CommittedPrimitiveIndex();
#endif
}

/// `getCommittedRayHitPrimitiveIndex` for a query that may meet alpha-masked triangles.
uint getCommittedRayHitPrimitiveIndex(RayQuery<RAY_FLAG_NONE> q)
{
#if GP_RT_CLUSTER_OPS
    const int clusterId = rayQueryGetIntersectionClusterIdNV(q, 1);
    return q.CommittedPrimitiveIndex() + (clusterId >= 0 ? uint(clusterId) : 0u);
#else
    return q.CommittedPrimitiveIndex();
#endif
}

/// Same for the candidate triangle an alpha test has to decide on.
uint getCandidateRayHitPrimitiveIndex(RayQuery<RAY_FLAG_NONE> q)
{
#if GP_RT_CLUSTER_OPS
    const int clusterId = rayQueryGetIntersectionClusterIdNV(q, 0);
    return q.CandidatePrimitiveIndex() + (clusterId >= 0 ? uint(clusterId) : 0u);
#else
    return q.CandidatePrimitiveIndex();
#endif
}

/// Reconstructed surface geometry at a ray-triangle intersection point.
struct RayHitSurface
{
    float3 localPosition;
    float3 worldPosition;
    float3 worldNormal;
    float3 geometricNormal;
    float4 worldTangent;
    float2 uv;
    float  uvPerWorldUnit;    // UV length one world unit spans on the triangle: turns a ray cone into a texture footprint.
    float  worldArea;         // World-space area of the triangle.
    uint   materialIndex;
};

/// Evaluated PBR material parameters at a ray-hit point (shared convention with Phase 9 Visibility Buffer shading).
struct RayHitMaterialEval
{
    float3 albedo;
    float  alpha;
    float3 shadingNormal;
    float  metallic;
    float  roughness;
    float  ao;
    float3 emissive;
};

#if defined(__spirv__)

/// Fetches a 16-bit index from `GeometryArena::Index16` via 4-byte-aligned BDA.
uint loadIndex16Bda(uint64_t index16Address, uint elementIndex)
{
    const uint byteOffset = elementIndex * 2u;
    const uint alignedByte = byteOffset & ~3u;
    const uint word = bdaLoadUint(bdaOffset(index16Address, uint64_t(alignedByte)));
    return ((byteOffset & 2u) != 0u) ? ((word >> 16u) & 0xFFFFu) : (word & 0xFFFFu);
}

/// Fetches the 3 LOD-local vertex indices of triangle `primitiveIndex` starting at `lodFirstIndex` via BDA.
uint3 fetchRayHitTriangleVertexIdsForLodBda(
    GeometryPoolBda pool,
    uint lodFirstIndex,
    uint primitiveIndex,
    bool useIndex16
)
{
    const uint baseIdx = lodFirstIndex + primitiveIndex * 3u;
    if (useIndex16)
    {
        return uint3(
            loadIndex16Bda(pool.index16, baseIdx + 0u),
            loadIndex16Bda(pool.index16, baseIdx + 1u),
            loadIndex16Bda(pool.index16, baseIdx + 2u)
        );
    }
    return uint3(
        bdaLoadUint(bdaOffset(pool.index32, uint64_t(baseIdx + 0u) * uint64_t(4))),
        bdaLoadUint(bdaOffset(pool.index32, uint64_t(baseIdx + 1u) * uint64_t(4))),
        bdaLoadUint(bdaOffset(pool.index32, uint64_t(baseIdx + 2u) * uint64_t(4)))
    );
}

/// Fetches the 3 mesh-local vertex indices of triangle `primitiveIndex` for `instance` via BDA.
uint3 fetchRayHitTriangleVertexIdsBda(
    GeometryPoolBda pool,
    SceneInstanceData instance,
    uint primitiveIndex,
    bool useIndex16
)
{
    return fetchRayHitTriangleVertexIdsForLodBda(pool, instance.firstIndex, primitiveIndex, useIndex16);
}

/// Reconstructs interpolated world-space surface attributes at an explicit per-LOD index and vertex offset.
/// `hitBarycentrics` is the hardware 2D `(b1, b2)` where `w = (1 - b1 - b2, b1, b2)`.
RayHitSurface reconstructRayHitSurfaceForLodBda(
    GeometryPoolBda pool,
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    uint lodFirstIndex,
    uint lodVertexOffset,
    uint primitiveIndex,
    float2 hitBarycentrics,
    bool useIndex16
)
{
    const uint3 vIds = fetchRayHitTriangleVertexIdsForLodBda(pool, lodFirstIndex, primitiveIndex, useIndex16);
    const uint4 streams = instance.vertexOffsets;

    float3 localPos[3];
    float3 worldPos[3];
    float3 worldNormal[3];
    float4 worldTangent[3];
    float2 uv0[3];

    [unroll]
    for (uint corner = 0u; corner < 3u; ++corner)
    {
        const uint vid = lodVertexOffset + ((corner == 0u) ? vIds.x : ((corner == 1u) ? vIds.y : vIds.z));
        localPos[corner] = loadVertexPositionBda(pool.positions, streams.x + vid);
        const TangentFrame frame = loadVertexTangentFrameBda(pool.tangentFrames, streams.y + vid);

        worldPos[corner] = transformPoint(worldFromLocal, localPos[corner]);
        worldNormal[corner] = transformVector(worldFromLocal, frame.normal);
        worldTangent[corner] = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
        uv0[corner] = loadVertexUVBda(pool.uv0, streams.z + vid, instance.uv0ScaleBias);
    }

    const float3 w = float3(1.0f - hitBarycentrics.x - hitBarycentrics.y, hitBarycentrics.x, hitBarycentrics.y);

    RayHitSurface surf;
    surf.localPosition = w.x * localPos[0] + w.y * localPos[1] + w.z * localPos[2];
    surf.worldPosition = w.x * worldPos[0] + w.y * worldPos[1] + w.z * worldPos[2];

    const float3 nRaw = w.x * worldNormal[0] + w.y * worldNormal[1] + w.z * worldNormal[2];
    const float nLenSq = dot(nRaw, nRaw);
    surf.worldNormal = (nLenSq > 1e-12f) ? (nRaw * rsqrt(nLenSq)) : float3(0.0f, 1.0f, 0.0f);

    const float3 gCross = cross(worldPos[1] - worldPos[0], worldPos[2] - worldPos[0]);
    const float gLenSq = dot(gCross, gCross);
    surf.geometricNormal = (gLenSq > 1e-12f) ? (gCross * rsqrt(gLenSq)) : surf.worldNormal;

    const float3 tRaw = w.x * worldTangent[0].xyz + w.y * worldTangent[1].xyz + w.z * worldTangent[2].xyz;
    const float tLenSq = dot(tRaw, tRaw);
    const float3 tNorm = (tLenSq > 1e-12f) ? (tRaw * rsqrt(tLenSq)) : float3(1.0f, 0.0f, 0.0f);
    surf.worldTangent = float4(tNorm, worldTangent[0].w);

    surf.uv = w.x * uv0[0] + w.y * uv0[1] + w.z * uv0[2];
    // sqrt(UV area / world area); both are twice the triangle's, so the factor cancels.
    const float2 uvEdge1 = uv0[1] - uv0[0];
    const float2 uvEdge2 = uv0[2] - uv0[0];
    const float uvArea = abs(uvEdge1.x * uvEdge2.y - uvEdge1.y * uvEdge2.x);
    surf.uvPerWorldUnit = (gLenSq > 1e-12f) ? sqrt(uvArea * rsqrt(gLenSq)) : 0.0f;
    surf.worldArea = 0.5f * sqrt(gLenSq);
    surf.materialIndex = instance.materialIndex;
    return surf;
}

/// Reconstructs interpolated world-space surface attributes from `(instance, worldFromLocal, primitiveIndex, bary)`.
/// `hitBarycentrics` is the hardware 2D `(b1, b2)` where `w = (1 - b1 - b2, b1, b2)`.
RayHitSurface reconstructRayHitSurfaceBda(
    GeometryPoolBda pool,
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    uint primitiveIndex,
    float2 hitBarycentrics,
    bool useIndex16
)
{
    return reconstructRayHitSurfaceForLodBda(
        pool,
        instance,
        worldFromLocal,
        instance.firstIndex,
        0u,
        primitiveIndex,
        hitBarycentrics,
        useIndex16
    );
}

/// Applies tangent-space normal map perturbation identically to Phase 9 Visibility Buffer shading.
float3 applyRayHitNormalMap(float3 worldNormal, float4 worldTangent, float3 tangentSpaceNormal, float normalScale)
{
    const float3 N = normalize(worldNormal);
    const float3 T = normalize(worldTangent.xyz - dot(worldTangent.xyz, N) * N);
    const float3 B = cross(N, T) * worldTangent.w;
    const float3 mapN = float3(tangentSpaceNormal.xy * normalScale, tangentSpaceNormal.z);
    return normalize(T * mapN.x + B * mapN.y + N * mapN.z);
}

#endif // defined(__spirv__)

#endif // GP_RAY_HIT_FETCH_HLSLI
