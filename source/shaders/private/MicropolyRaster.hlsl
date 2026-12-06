// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Compute Software Rasterizer for Micropolygons (RND-1102):
//   - `clearCS`: `[numthreads(8, 8, 1)]` zeroes `gSwVisBuffer64` (`uint64_t` buffer, 1 word per pixel).
//   - `mainCS` : `[numthreads(128, 1, 1)]` dispatched via `dispatchIndirectComputeShader(gSwIndirectArgs, 0)` (1 workgroup
//                per SW-classified cluster from `gSwClusterIndices`). Transforms up to 64 cluster vertices into LDS, then
//                evaluates exact screen-space edge equations with Vulkan top-left fill tie-breaking and writes
//                `((uint64_t)asuint(depth) << 32) | visId` into `gSwVisBuffer64` via lock-free 64-bit `InterlockedMax`
//                (`shaderBufferInt64Atomics`), leveraging Reverse-Z so closer fragments win without locks.

#define GP_VISBUFFER_ENABLE_INT64
#include "GpuScene.hlsli"
#include "VisibilityBuffer.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4x4 uViewProj;
uint4 uRasterParams;   // x: width, y: height, z: cullBackfaces (0/1), w: unused.

[[vk::binding(1)]] ByteAddressBuffer gPositions;
[[vk::binding(2)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(3)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(4)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(5)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(6)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(7)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(8)]] StructuredBuffer<uint> gSwClusterIndices;
[[vk::binding(9)]] RWStructuredBuffer<uint64_t> gSwVisBuffer64;

[numthreads(8, 8, 1)]
void clearCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uRasterParams.x || dtid.y >= uRasterParams.y)
    {
        return;
    }
    gSwVisBuffer64[dtid.y * uRasterParams.x + dtid.x] = uint64_t(0);
}

groupshared float4 sScreenVerts[GP_MAX_MESHLET_VERTICES];

uint loadMeshletTriangleByte(uint byteOffset)
{
    const uint alignedWord = gMeshletTriangles.Load(byteOffset & ~3u);
    const uint shift = (byteOffset & 3u) * 8u;
    return (alignedWord >> shift) & 0xFFu;
}

// Top-left edge rule in Y-down Vulkan screen space for triangles normalized to `area2 > 0` (CW in Y-down):
// left edges go up (`d.y < 0`) and top horizontal edges go right (`d.y == 0 && d.x > 0`).
bool isTopLeftEdge(float2 a, float2 b)
{
    const float2 d = b - a;
    return (d.y < 0.0f) || (d.y == 0.0f && d.x > 0.0f);
}

[numthreads(128, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    const uint visibleClusterSlot = gSwClusterIndices[groupId.x];
    const VisibleCluster vc = gVisibleClusters[visibleClusterSlot];
    const SceneInstanceData inst = gInstanceData[vc.instanceIndex];
    const PackedTransform3x4 xform = gWorldFromLocal[vc.instanceIndex];
    const Meshlet m = gMeshlets[vc.meshletIndex];

    const uint vertexCount = getMeshletVertexCount(m);
    const uint triangleCount = getMeshletTriangleCount(m);
    const float2 targetSize = float2(float(uRasterParams.x), float(uRasterParams.y));

    // Phase A: Transform all cluster vertices (<= 64) into LDS screen space (`xy`: pixel coords, `z`: Reverse-Z, `w`: clipW).
    if (gtid.x < vertexCount)
    {
        const uint globalMeshletVertex = inst.meshletRange.z + m.vertexOffset + gtid.x;
        const uint localVertexIndex = gMeshletVertices.Load(globalMeshletVertex * 4u);
        const uint globalVertexIndex = inst.vertexOffsets.x + localVertexIndex;
        const float3 localPos = loadVertexPosition(gPositions, globalVertexIndex);
        precise const float3 worldPos = transformPoint(xform, localPos);
        const float4 clipPos = mul(uViewProj, float4(worldPos, 1.0f));
        const float invW = (clipPos.w > 1.0e-6f) ? (1.0f / clipPos.w) : 0.0f;
        const float3 ndc = clipPos.xyz * invW;
        // Snap screen coordinates to 1/256 px (8-bit sub-pixel precision matching hardware rasterizers).
        const float2 screenPos = float2((ndc.x * 0.5f + 0.5f) * targetSize.x, (0.5f - ndc.y * 0.5f) * targetSize.y);
        const float2 snappedPos = round(screenPos * 256.0f) * (1.0f / 256.0f);
        sScreenVerts[gtid.x] = float4(snappedPos, ndc.z, clipPos.w);
    }

    GroupMemoryBarrierWithGroupSync();

    // Phase B: Rasterize one triangle per thread (`gtid.x < triangleCount <= 124`).
    if (gtid.x >= triangleCount)
    {
        return;
    }

    const uint triId = gtid.x;
    const uint triByteBase = inst.meshletRange.w + m.triangleOffset + triId * GP_MESHLET_TRIANGLE_STRIDE;
    const uint i0 = loadMeshletTriangleByte(triByteBase + 0u);
    const uint i1 = loadMeshletTriangleByte(triByteBase + 1u);
    const uint i2 = loadMeshletTriangleByte(triByteBase + 2u);

    float4 sv0 = sScreenVerts[i0];
    float4 sv1 = sScreenVerts[i1];
    float4 sv2 = sScreenVerts[i2];

    // Near-plane clipping guard (straddling clusters are routed to HW by `RND-1101`).
    if (sv0.w <= 1.0e-6f || sv1.w <= 1.0e-6f || sv2.w <= 1.0e-6f)
    {
        return;
    }

    float2 p0 = sv0.xy;
    float2 p1 = sv1.xy;
    float2 p2 = sv2.xy;
    float z0 = sv0.z;
    float z1 = sv1.z;
    float z2 = sv2.z;

    float area2 = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x);
    if (abs(area2) < 1.0e-8f)
    {
        return;
    }

    // In Y-down screen space, CCW front-facing triangles have `area2 < 0`.
    const bool isDoubleSided = (vc.flags & GP_MESHLET_FLAG_DOUBLE_SIDED) != 0u;
    if (uRasterParams.z != 0u && !isDoubleSided && area2 > 0.0f)
    {
        return;
    }

    // Normalize orientation so `area2 > 0` (CCW in Y-down) and inside is uniformly `E >= 0`.
    if (area2 < 0.0f)
    {
        const float2 tmpP = p1;
        p1 = p2;
        p2 = tmpP;
        const float tmpZ = z1;
        z1 = z2;
        z2 = tmpZ;
        area2 = -area2;
    }

    const float2 minF = min(p0, min(p1, p2));
    const float2 maxF = max(p0, max(p1, p2));

    // Pixel centers lie at `(x + 0.5, y + 0.5)`.
    const int minX = max(int(ceil(minF.x - 0.5f)), 0);
    const int minY = max(int(ceil(minF.y - 0.5f)), 0);
    const int maxX = min(int(floor(maxF.x - 0.5f)), int(uRasterParams.x) - 1);
    const int maxY = min(int(floor(maxF.y - 0.5f)), int(uRasterParams.y) - 1);

    if (minX > maxX || minY > maxY)
    {
        return;
    }

    // Edge equations: E0(P) for (p1 -> p2), E1(P) for (p2 -> p0), E2(P) for (p0 -> p1).
    const float2 d0 = p2 - p1;
    const float2 d1 = p0 - p2;
    const float2 d2 = p1 - p0;

    const bool tl0 = isTopLeftEdge(p1, p2);
    const bool tl1 = isTopLeftEdge(p2, p0);
    const bool tl2 = isTopLeftEdge(p0, p1);

    const float invArea2 = 1.0f / area2;
    const uint visId = packVisBufferId(visibleClusterSlot, triId);
    const uint width = uRasterParams.x;

    const float startX = float(minX) + 0.5f;
    const float startY = float(minY) + 0.5f;

    float e0Row = d0.x * (startY - p1.y) - d0.y * (startX - p1.x);
    float e1Row = d1.x * (startY - p2.y) - d1.y * (startX - p2.x);
    float e2Row = d2.x * (startY - p0.y) - d2.y * (startX - p0.x);

    for (int py = minY; py <= maxY; ++py)
    {
        float e0 = e0Row;
        float e1 = e1Row;
        float e2 = e2Row;

        for (int px = minX; px <= maxX; ++px)
        {
            const bool inside =
                (e0 > 0.0f || (e0 == 0.0f && tl0)) &&
                (e1 > 0.0f || (e1 == 0.0f && tl1)) &&
                (e2 > 0.0f || (e2 == 0.0f && tl2));
            if (inside)
            {
                const float w0 = e0 * invArea2;
                const float w1 = e1 * invArea2;
                const float w2 = 1.0f - w0 - w1;
                const float depth = w0 * z0 + w1 * z1 + w2 * z2;
                if (depth > 0.0f && depth <= 1.0f)
                {
                    const uint64_t packed64 = packVisBuffer64(asuint(depth), visId);
                    InterlockedMax(gSwVisBuffer64[uint(py) * width + uint(px)], packed64);
                }
            }
            e0 -= d0.y;
            e1 -= d1.y;
            e2 -= d2.y;
        }
        e0Row += d0.x;
        e1Row += d1.x;
        e2Row += d2.x;
    }
}
