// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Compute Software Rasterizer for Micropolygons (RND-1102):
//   - `clearCS`: `[numthreads(8, 8, 1)]` zeroes `gSwVisBuffer64` (`uint64_t` buffer, 1 word per pixel).
//   - `mainCS` : `[numthreads(128, 1, 1)]` dispatched via `dispatchIndirectComputeShader(gSwIndirectArgs, 0 or 16)` (1
//                workgroup per SW-classified cluster from `gSwClusterIndices`, wrapped into Y past 65,535 groups; see
//                `SwRasterArgs.hlsli`). Transforms up to 64 cluster vertices into LDS, then
//                evaluates exact screen-space edge equations with Vulkan top-left fill tie-breaking and writes
//                `((uint64_t)asuint(depth) << 32) | visId` into `gSwVisBuffer64` via lock-free 64-bit `InterlockedMax`
//                (`shaderBufferInt64Atomics`), leveraging Reverse-Z so closer fragments win without locks.

#define GP_VISBUFFER_ENABLE_INT64
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterArgs.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4x4 uViewProj;
uint4 uRasterParams;   // x: width, y: height, z: cullBackfaces (0/1), w: uint offset of the pass record in gSwRasterArgs.

[[vk::binding(1)]] ByteAddressBuffer gPositions;
[[vk::binding(2)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(3)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(4)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(5)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(6)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(7)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(8)]] StructuredBuffer<uint> gSwClusterIndices;
[[vk::binding(9)]] RWStructuredBuffer<uint64_t> gSwVisBuffer64;
[[vk::binding(10)]] ByteAddressBuffer gGeometryPagePool;
[[vk::binding(11)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(12)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;
[[vk::binding(13)]] StructuredBuffer<uint> gSwRasterArgs;   // The indirect args buffer itself, read for the count.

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
    // Group-uniform exit, so every remaining group still reaches the barrier below with all its lanes.
    const uint swSlot = getSwRasterClusterSlot(groupId);
    if (swSlot >= gSwRasterArgs[uRasterParams.w + kSwRasterArgsClusterCount])
    {
        return;
    }
    const uint visibleClusterSlot = gSwClusterIndices[swSlot];
    const VisibleCluster vc = gVisibleClusters[visibleClusterSlot];
    const PackedTransform3x4 xform = gWorldFromLocal[vc.instanceIndex];
    const bool isPaged = (vc.flags & GP_VISIBLE_CLUSTER_FLAG_PAGED) != 0u;

    Meshlet m;
    ClusterPageHeader pageHdr;
    ClusterPositionQuantization pageQuant;
    uint pageBase = 0u;
    SceneInstanceData inst;
    if (isPaged)
    {
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        const PageResidencyEntry res = gPageResidencyTable[fixup.pageIndex];
        pageBase = res.byteOffset;
        pageHdr = loadClusterPageHeader(gGeometryPagePool, pageBase);
        m = loadPageMeshlet(gGeometryPagePool, pageBase, pageHdr, fixup.localClusterIndex);
        pageQuant = loadPageQuantization(gGeometryPagePool, pageBase, pageHdr, fixup.localClusterIndex);
    }
    else
    {
        inst = gInstanceData[vc.instanceIndex];
        m = gMeshlets[vc.meshletIndex];
    }

    const uint vertexCount = getMeshletVertexCount(m);
    const uint triangleCount = getMeshletTriangleCount(m);
    const float2 targetSize = float2(float(uRasterParams.x), float(uRasterParams.y));

    // Phase A: Transform all cluster vertices (<= 64) into LDS screen space (`xy`: pixel coords, `z`: Reverse-Z, `w`: clipW).
    if (gtid.x < vertexCount)
    {
        float3 localPos;
        if (isPaged)
        {
            localPos = loadPageVertexPosition(gGeometryPagePool, pageBase, pageHdr, pageQuant, m.vertexOffset + gtid.x);
        }
        else
        {
            const uint globalMeshletVertex = inst.meshletRange.z + m.vertexOffset + gtid.x;
            const uint localVertexIndex = gMeshletVertices.Load(globalMeshletVertex * 4u);
            const uint globalVertexIndex = inst.vertexOffsets.x + localVertexIndex;
            localPos = loadVertexPosition(gPositions, globalVertexIndex);
        }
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
    uint i0;
    uint i1;
    uint i2;
    if (isPaged)
    {
        const uint triByteBase = m.triangleOffset + triId * GP_MESHLET_TRIANGLE_STRIDE;
        i0 = loadPageTriangleByte(gGeometryPagePool, pageBase, pageHdr, triByteBase + 0u);
        i1 = loadPageTriangleByte(gGeometryPagePool, pageBase, pageHdr, triByteBase + 1u);
        i2 = loadPageTriangleByte(gGeometryPagePool, pageBase, pageHdr, triByteBase + 2u);
    }
    else
    {
        const uint triByteBase = inst.meshletRange.w + m.triangleOffset + triId * GP_MESHLET_TRIANGLE_STRIDE;
        i0 = loadMeshletTriangleByte(triByteBase + 0u);
        i1 = loadMeshletTriangleByte(triByteBase + 1u);
        i2 = loadMeshletTriangleByte(triByteBase + 2u);
    }

    float4 sv0 = sScreenVerts[i0];
    float4 sv1 = sScreenVerts[i1];
    float4 sv2 = sScreenVerts[i2];

    // No clipping: `isClusterSwRasterCandidate` keeps near-plane straddling clusters on HW; this guards bad input only.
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

    // Early screen-space frustum & sub-pixel bounding-box culling before edge-equation setup (NG-402).
    const float2 minF = min(p0, min(p1, p2));
    const float2 maxF = max(p0, max(p1, p2));
    if (maxF.x < 0.5f || maxF.y < 0.5f || minF.x >= (targetSize.x - 0.5f) || minF.y >= (targetSize.y - 0.5f))
    {
        return;
    }

    // Pixel centers lie at `(x + 0.5, y + 0.5)`; reject sub-pixel triangles covering zero pixel centers.
    const int minX = max(int(ceil(minF.x - 0.5f)), 0);
    const int minY = max(int(ceil(minF.y - 0.5f)), 0);
    const int maxX = min(int(floor(maxF.x - 0.5f)), int(uRasterParams.x) - 1);
    const int maxY = min(int(floor(maxF.y - 0.5f)), int(uRasterParams.y) - 1);
    if (minX > maxX || minY > maxY)
    {
        return;
    }

    // Zero-area & backface culling before edge setup.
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

    // Precompute incremental scanline depth gradients (`dz/dx`, `dz/dy`) to avoid per-pixel barycentric division.
    const float dz0 = z0 - z2;
    const float dz1 = z1 - z2;
    float zRow = z2 + (e0Row * dz0 + e1Row * dz1) * invArea2;
    const float dzDx = (-d0.y * dz0 - d1.y * dz1) * invArea2;
    const float dzDy = (d0.x * dz0 + d1.x * dz1) * invArea2;

    for (int py = minY; py <= maxY; ++py)
    {
        float e0 = e0Row;
        float e1 = e1Row;
        float e2 = e2Row;
        float depth = zRow;

        for (int px = minX; px <= maxX; ++px)
        {
            const bool inside =
                (e0 > 0.0f || (e0 == 0.0f && tl0)) &&
                (e1 > 0.0f || (e1 == 0.0f && tl1)) &&
                (e2 > 0.0f || (e2 == 0.0f && tl2));
            if (inside && depth > 0.0f && depth <= 1.0f)
            {
                const uint64_t packed64 = packVisBuffer64(asuint(depth), visId);
                InterlockedMax(gSwVisBuffer64[uint(py) * width + uint(px)], packed64);
            }
            e0 -= d0.y;
            e1 -= d1.y;
            e2 -= d2.y;
            depth += dzDx;
        }
        e0Row += d0.x;
        e1Row += d1.x;
        e2Row += d2.x;
        zRow += dzDy;
    }
}
