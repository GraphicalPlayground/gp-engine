// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer attribute reconstruction (RND-902):
//   1. Fetches the 3 triangle vertices of a Visibility Buffer hit via 64-bit Buffer Device Addresses (`GeometryPool`).
//   2. Computes perspective-correct barycentric weights and exact analytic screen-space partial derivatives
//      (`ddx` / `ddy`) using the screen-space NDC Jacobian + quotient rule (zero 2x2 quad helper-lane artifacts).
//   3. Reconstructs world position, normal, tangent frame, UV0, and (`uvDdx`, `uvDdy`) ready for `SampleGrad()`.
//
// Coordinate convention (matches `DeferredCommon.hlsli`):
//   - Top-left pixel `(0, 0)` maps to NDC `(-1, +1)` (Vulkan negated-height viewport).
//   - `+1 px` along `+X` steps NDC by `(+2 / viewportWidth, 0)`.
//   - `+1 px` along `+Y` steps NDC by `(0, -2 / viewportHeight)`.
//   - Reverse-Z depth (`1.0` near, `0.0` far).

#ifndef GP_VISBUFFER_RESOLVE_HLSLI
#define GP_VISBUFFER_RESOLVE_HLSLI

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

/// 64-bit Buffer Device Addresses for every `GeometryPool` arena (96 bytes, mirrors `GeometryPoolAddresses` 1:1).
struct GeometryPoolBda
{
    uint64_t positions;          // GeometryArena::Position (0)
    uint64_t tangentFrames;      // GeometryArena::TangentFrame (1)
    uint64_t uv0;                // GeometryArena::UV0 (2)
    uint64_t uv1;                // GeometryArena::UV1 (3)
    uint64_t colors;             // GeometryArena::Color (4)
    uint64_t skin;               // GeometryArena::Skin (5)
    uint64_t index16;            // GeometryArena::Index16 (6)
    uint64_t index32;            // GeometryArena::Index32 (7)
    uint64_t meshlets;           // GeometryArena::Meshlet (8)
    uint64_t meshletBounds;      // GeometryArena::MeshletBounds (9)
    uint64_t meshletVertices;    // GeometryArena::MeshletVertex (10)
    uint64_t meshletTriangles;   // GeometryArena::MeshletTriangle (11)
};

/// Perspective-correct barycentric weights and their exact analytic screen-space derivatives (`ddx` / `ddy`).
struct VisBufferBarycentrics
{
    float3 lambda;   // Perspective-correct weights `(w0, w1, w2)` summing to 1.
    float3 ddx;      // Analytic partial derivative `d(lambda) / d(pixelX)`.
    float3 ddy;      // Analytic partial derivative `d(lambda) / d(pixelY)` (top-down screen Y).
    float depth;     // Interpolated Reverse-Z NDC depth at the sample point.
};

/// Three fetched triangle vertices in local, world, and clip space, ready for barycentric interpolation.
struct VisBufferTriangle
{
    float4 clipPos[3];
    float3 localPos[3];
    float3 prevLocalPos[3];   // Last frame's local positions: differ from `localPos` only on a skinned instance.
    float3 worldPos[3];
    float3 worldNormal[3];
    float4 worldTangent[3];
    float2 uv0[3];
};

/// Reconstructed per-pixel surface attributes with analytic UV gradients for hardware-free `SampleGrad()`.
struct VisBufferSurface
{
    float3 localPosition;
    float3 prevLocalPosition;
    float3 worldPosition;
    float3 worldNormal;
    float4 worldTangent;
    float2 uv;
    float2 uvDdx;
    float2 uvDdy;
    float depth;
};

/// Computes perspective-correct barycentrics and exact analytic screen-space derivatives (`ddx` / `ddy`)
/// for a triangle with clip-space vertices `(clip0, clip1, clip2)` at NDC coordinate `pixelNdc`.
/// `invViewportSize` is `1.0 / float2(viewportWidth, viewportHeight)`.
VisBufferBarycentrics computeVisBufferBarycentrics(
    float4 clip0,
    float4 clip1,
    float4 clip2,
    float2 pixelNdc,
    float2 invViewportSize
)
{
    const float3 invW = float3(
        abs(clip0.w) > 1e-7f ? rcp(clip0.w) : 0.0f,
        abs(clip1.w) > 1e-7f ? rcp(clip1.w) : 0.0f,
        abs(clip2.w) > 1e-7f ? rcp(clip2.w) : 0.0f
    );

    const float2 ndc0 = clip0.xy * invW.x;
    const float2 ndc1 = clip1.xy * invW.y;
    const float2 ndc2 = clip2.xy * invW.z;

    const float2 e10 = ndc1 - ndc0;
    const float2 e20 = ndc2 - ndc0;
    const float det = e10.x * e20.y - e10.y * e20.x;

    VisBufferBarycentrics result;
    if (abs(det) < 1e-12f)
    {
        result.lambda = float3(1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f);
        result.ddx = float3(0.0f, 0.0f, 0.0f);
        result.ddy = float3(0.0f, 0.0f, 0.0f);
        result.depth = (clip0.z * invW.x + clip1.z * invW.y + clip2.z * invW.z) * (1.0f / 3.0f);
        return result;
    }

    const float invDet = rcp(det);
    const float2 d0 = pixelNdc - ndc0;

    // Affine screen-space barycentrics `s = (s0, s1, s2)` in NDC.
    const float s1 = (d0.x * e20.y - d0.y * e20.x) * invDet;
    const float s2 = (e10.x * d0.y - e10.y * d0.x) * invDet;
    const float s0 = 1.0f - s1 - s2;
    const float3 s = float3(s0, s1, s2);

    // Exact partial derivatives of `s` with respect to NDC `(x, y)`.
    const float3 dsDxNdc = float3(ndc1.y - ndc2.y, e20.y, -e10.y) * invDet;
    const float3 dsDyNdc = float3(ndc2.x - ndc1.x, -e20.x, e10.x) * invDet;

    // Chain rule from NDC to pixel steps: `dNdcX / dPx = +2 / W`, `dNdcY / dPy = -2 / H` (flipped-Y Vulkan viewport).
    const float3 dsDdx = dsDxNdc * (2.0f * invViewportSize.x);
    const float3 dsDdy = dsDyNdc * (-2.0f * invViewportSize.y);

    // Perspective correction via quotient rule on `lambda_i = (s_i * invW_i) / dot(s, invW)`.
    const float denom = dot(s, invW);
    const float invDenom = abs(denom) > 1e-12f ? rcp(denom) : 0.0f;
    const float3 lambda = (s * invW) * invDenom;

    const float dDenomDdx = dot(dsDdx, invW);
    const float dDenomDdy = dot(dsDdy, invW);

    result.lambda = lambda;
    result.ddx = (dsDdx * invW - lambda * dDenomDdx) * invDenom;
    result.ddy = (dsDdy * invW - lambda * dDenomDdy) * invDenom;
    result.depth = dot(s, float3(clip0.z * invW.x, clip1.z * invW.y, clip2.z * invW.z));
    return result;
}

float visInterpolate(VisBufferBarycentrics bary, float a0, float a1, float a2)
{
    return bary.lambda.x * a0 + bary.lambda.y * a1 + bary.lambda.z * a2;
}

float2 visInterpolate(VisBufferBarycentrics bary, float2 a0, float2 a1, float2 a2)
{
    return bary.lambda.x * a0 + bary.lambda.y * a1 + bary.lambda.z * a2;
}

float3 visInterpolate(VisBufferBarycentrics bary, float3 a0, float3 a1, float3 a2)
{
    return bary.lambda.x * a0 + bary.lambda.y * a1 + bary.lambda.z * a2;
}

float2 visInterpolateDdx(VisBufferBarycentrics bary, float2 a0, float2 a1, float2 a2)
{
    return bary.ddx.x * a0 + bary.ddx.y * a1 + bary.ddx.z * a2;
}

float2 visInterpolateDdy(VisBufferBarycentrics bary, float2 a0, float2 a1, float2 a2)
{
    return bary.ddy.x * a0 + bary.ddy.y * a1 + bary.ddy.z * a2;
}

float3 visInterpolateDdx(VisBufferBarycentrics bary, float3 a0, float3 a1, float3 a2)
{
    return bary.ddx.x * a0 + bary.ddx.y * a1 + bary.ddx.z * a2;
}

float3 visInterpolateDdy(VisBufferBarycentrics bary, float3 a0, float3 a1, float3 a2)
{
    return bary.ddy.x * a0 + bary.ddy.y * a1 + bary.ddy.z * a2;
}

/// Perspective-correct barycentrics and their screen-space derivatives at the center of pixel `pixel`.
VisBufferBarycentrics computeVisBufferPixelBarycentrics(VisBufferTriangle tri, uint2 pixel, float2 viewportSize)
{
    const float2 invViewport = rcp(max(viewportSize, float2(1.0f, 1.0f)));
    const float2 uv = (float2(pixel) + 0.5f) * invViewport;
    const float2 pixelNdc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    return computeVisBufferBarycentrics(tri.clipPos[0], tri.clipPos[1], tri.clipPos[2], pixelNdc, invViewport);
}

/// Evaluates all surface attributes and analytic UV gradients at pixel `pixel` of a `viewportSize` target.
VisBufferSurface resolveVisBufferSurface(VisBufferTriangle tri, uint2 pixel, float2 viewportSize)
{
    const VisBufferBarycentrics bary = computeVisBufferPixelBarycentrics(tri, pixel, viewportSize);

    VisBufferSurface surf;
    surf.localPosition = visInterpolate(bary, tri.localPos[0], tri.localPos[1], tri.localPos[2]);
    surf.prevLocalPosition = visInterpolate(bary, tri.prevLocalPos[0], tri.prevLocalPos[1], tri.prevLocalPos[2]);
    surf.worldPosition = visInterpolate(bary, tri.worldPos[0], tri.worldPos[1], tri.worldPos[2]);

    const float3 nRaw = visInterpolate(bary, tri.worldNormal[0], tri.worldNormal[1], tri.worldNormal[2]);
    const float nLenSq = dot(nRaw, nRaw);
    surf.worldNormal = (nLenSq > 1e-12f) ? (nRaw * rsqrt(nLenSq)) : float3(0.0f, 1.0f, 0.0f);

    const float3 tRaw = visInterpolate(bary, tri.worldTangent[0].xyz, tri.worldTangent[1].xyz, tri.worldTangent[2].xyz);
    const float tLenSq = dot(tRaw, tRaw);
    const float3 tNorm = (tLenSq > 1e-12f) ? (tRaw * rsqrt(tLenSq)) : float3(1.0f, 0.0f, 0.0f);
    surf.worldTangent = float4(tNorm, tri.worldTangent[0].w);

    surf.uv = visInterpolate(bary, tri.uv0[0], tri.uv0[1], tri.uv0[2]);
    surf.uvDdx = visInterpolateDdx(bary, tri.uv0[0], tri.uv0[1], tri.uv0[2]);
    surf.uvDdy = visInterpolateDdy(bary, tri.uv0[0], tri.uv0[1], tri.uv0[2]);
    surf.depth = bary.depth;
    return surf;
}

#if defined(__spirv__)

/// Loads a single byte from the `MeshletTriangle` arena via 4-byte-aligned Buffer Device Address.
uint loadMeshletTriangleByteBda(uint64_t meshletTriangleAddress, uint byteOffset)
{
    const uint alignedByte = byteOffset & ~3u;
    const uint word = bdaLoadUint(bdaOffset(meshletTriangleAddress, uint64_t(alignedByte)));
    return (word >> ((byteOffset & 3u) * 8u)) & 0xFFu;
}

/// Fetches the 3 mesh-local vertex indices of `(meshletIndex, triangleId)` via BDA.
uint3 fetchClusterTriangleVertexIdsBda(
    GeometryPoolBda pool,
    SceneInstanceData instance,
    uint meshletIndex,
    uint triangleId
)
{
    const Meshlet m = loadMeshletBda(pool.meshlets, meshletIndex);
    const uint baseByte = instance.meshletRange.w + m.triangleOffset + triangleId * 3u;

    const uint local0 = loadMeshletTriangleByteBda(pool.meshletTriangles, baseByte + 0u);
    const uint local1 = loadMeshletTriangleByteBda(pool.meshletTriangles, baseByte + 1u);
    const uint local2 = loadMeshletTriangleByteBda(pool.meshletTriangles, baseByte + 2u);

    const uint vBase = instance.meshletRange.z + m.vertexOffset;
    const uint v0 = bdaLoadUint(bdaOffset(pool.meshletVertices, uint64_t(vBase + local0) * uint64_t(4)));
    const uint v1 = bdaLoadUint(bdaOffset(pool.meshletVertices, uint64_t(vBase + local1) * uint64_t(4)));
    const uint v2 = bdaLoadUint(bdaOffset(pool.meshletVertices, uint64_t(vBase + local2) * uint64_t(4)));
    return uint3(v0, v1, v2);
}

/// Fetches all 3 triangle vertices via BDA from `GeometryPool` and transforms them into world and clip space.
/// `skinningOffset` (`loadInstanceSkinningOffset`) finds a skinned instance's previous pose in the position stream.
VisBufferTriangle fetchVisBufferTriangleBda(
    GeometryPoolBda pool,
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    float4x4 viewProj,
    uint meshletIndex,
    uint triangleId,
    uint skinningOffset
)
{
    const uint3 vIds = fetchClusterTriangleVertexIdsBda(pool, instance, meshletIndex, triangleId);
    const uint4 streams = instance.vertexOffsets;

    VisBufferTriangle tri;
    [unroll]
    for (uint corner = 0u; corner < 3u; ++corner)
    {
        const uint vid = (corner == 0u) ? vIds.x : ((corner == 1u) ? vIds.y : vIds.z);
        const float3 localPos = loadVertexPositionBda(pool.positions, streams.x + vid);
        const TangentFrame frame = loadVertexTangentFrameBda(pool.tangentFrames, streams.y + vid);

        precise const float3 worldPos = transformPoint(worldFromLocal, localPos);
        tri.localPos[corner] = localPos;
        tri.prevLocalPos[corner] = (skinningOffset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET)
                                       ? localPos
                                       : loadVertexPositionBda(pool.positions, streams.x + vid + skinningOffset);
        tri.worldPos[corner] = worldPos;
        tri.clipPos[corner] = mul(viewProj, float4(worldPos, 1.0f));
        tri.worldNormal[corner] = transformVector(worldFromLocal, frame.normal);
        tri.worldTangent[corner] = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
        tri.uv0[corner] = loadVertexUVBda(pool.uv0, streams.z + vid, instance.uv0ScaleBias);
    }
    return tri;
}

/// Fetches all 3 triangle vertices directly from `GeometryPagePool` (`NG-305`) using the cluster's
/// `ClusterPageFixupEntry` and `PageResidencyEntry` (`physicalSlot * pageSlotBytes + localOffset`).
VisBufferTriangle fetchPagedVisBufferTriangle(
    ByteAddressBuffer pagePool,
    ClusterPageFixupEntry fixup,
    PageResidencyEntry residency,
    PackedTransform3x4 worldFromLocal,
    float4x4 viewProj,
    uint triangleId
)
{
    const uint pageBase = residency.byteOffset;
    const ClusterPageHeader hdr = loadClusterPageHeader(pagePool, pageBase);
    const Meshlet m = loadPageMeshlet(pagePool, pageBase, hdr, fixup.localClusterIndex);
    const ClusterPositionQuantization quant = loadPageQuantization(pagePool, pageBase, hdr, fixup.localClusterIndex);
    const float4 uvScaleBias = loadPageUvScaleBias(pagePool, pageBase, hdr, fixup.localClusterIndex);

    const uint triByteBase = m.triangleOffset + triangleId * GP_MESHLET_TRIANGLE_STRIDE;
    const uint local0 = loadPageTriangleByte(pagePool, pageBase, hdr, triByteBase + 0u);
    const uint local1 = loadPageTriangleByte(pagePool, pageBase, hdr, triByteBase + 1u);
    const uint local2 = loadPageTriangleByte(pagePool, pageBase, hdr, triByteBase + 2u);

    VisBufferTriangle tri;
    [unroll]
    for (uint corner = 0u; corner < 3u; ++corner)
    {
        const uint localVert = (corner == 0u) ? local0 : ((corner == 1u) ? local1 : local2);
        const uint pageVert = m.vertexOffset + localVert;
        const float3 localPos = loadPageVertexPosition(pagePool, pageBase, hdr, quant, pageVert);
        const TangentFrame frame = loadPageVertexTangentFrame(pagePool, pageBase, hdr, pageVert);

        precise const float3 worldPos = transformPoint(worldFromLocal, localPos);
        tri.localPos[corner] = localPos;
        tri.prevLocalPos[corner] = localPos;   // Paged clusters are rigid: a skinned instance never pages.
        tri.worldPos[corner] = worldPos;
        tri.clipPos[corner] = mul(viewProj, float4(worldPos, 1.0f));
        tri.worldNormal[corner] = transformVector(worldFromLocal, frame.normal);
        tri.worldTangent[corner] = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
        tri.uv0[corner] = loadPageVertexUV0(pagePool, pageBase, hdr, pageVert, uvScaleBias);
    }
    return tri;
}

#endif // defined(__spirv__)

#endif // GP_VISBUFFER_RESOLVE_HLSLI
