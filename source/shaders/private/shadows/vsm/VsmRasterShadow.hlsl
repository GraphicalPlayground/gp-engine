// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map micropolygon compute shadow rasterizer:
//   Dispatched ONLY for dirty physical pages (`VsmDirtyPageRecord`). Transforms up to 64 cluster vertices into the
//   target 128x128 physical page's local pixel space and writes Reverse-Z shadow depth into the `Texture2DArray<uint>`
//   physical pool via lock-free 32-bit `InterlockedMax(gPhysicalPagePool[uint3(x, y, slice)], asuint(depth))` so closer
//   shadow casters win without locks.

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

float4x4 uLightViewProj;
uint4 uRasterParams;   // x: physicalPageIndex, y: virtualPageX, z: virtualPageY, w: clusterIndex.
uint4 uPoolParams;     // x: atlasPagesX, y: sliceIndex (0 = dynamic, 1 = static), z: 0, w: 0.

[[vk::binding(1)]] ByteAddressBuffer gPositions;
[[vk::binding(2)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(3)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(4)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(5)]] RWTexture2DArray<uint> gPhysicalPagePool;

groupshared float4 sPageVerts[GP_MAX_MESHLET_VERTICES];

uint loadVsmTriangleByte(uint byteOffset)
{
    const uint alignedWord = gMeshletTriangles.Load(byteOffset & ~3u);
    const uint shift = (byteOffset & 3u) * 8u;
    return (alignedWord >> shift) & 0xFFu;
}

bool isVsmTopLeftEdge(float2 a, float2 b)
{
    const float2 d = b - a;
    return (d.y < 0.0f) || (d.y == 0.0f && d.x > 0.0f);
}

[numthreads(128, 1, 1)]
void mainCS(uint3 gtid : SV_GroupThreadID)
{
    const Meshlet m = gMeshlets[uRasterParams.w];
    const uint vertexCount = getMeshletVertexCount(m);
    const uint triangleCount = getMeshletTriangleCount(m);
    const float2 pageOriginPx = float2(float(uRasterParams.y * GP_VSM_PAGE_SIZE), float(uRasterParams.z * GP_VSM_PAGE_SIZE));

    if (gtid.x < vertexCount)
    {
        const uint globalVertIdx = gMeshletVertices.Load((m.vertexOffset + gtid.x) * 4u);
        const float3 worldPos = loadVertexPosition(gPositions, globalVertIdx);
        const float4 clipPos = mul(uLightViewProj, float4(worldPos, 1.0f));
        const float invW = (abs(clipPos.w) > 1.0e-6f) ? (1.0f / clipPos.w) : 1.0f;
        const float3 ndc = clipPos.xyz * invW;
        const float2 virtualPx = float2(
            (ndc.x * 0.5f + 0.5f) * float(GP_VSM_VIRTUAL_RES),
            (0.5f - ndc.y * 0.5f) * float(GP_VSM_VIRTUAL_RES)
        );
        const float2 localPx = round((virtualPx - pageOriginPx) * 256.0f) * (1.0f / 256.0f);
        sPageVerts[gtid.x] = float4(localPx, ndc.z, clipPos.w);
    }

    GroupMemoryBarrierWithGroupSync();

    if (gtid.x >= triangleCount)
    {
        return;
    }

    const uint triByteBase = m.triangleOffset + gtid.x * GP_MESHLET_TRIANGLE_STRIDE;
    const uint i0 = loadVsmTriangleByte(triByteBase + 0u);
    const uint i1 = loadVsmTriangleByte(triByteBase + 1u);
    const uint i2 = loadVsmTriangleByte(triByteBase + 2u);

    const float4 sv0 = sPageVerts[i0];
    const float4 sv1 = sPageVerts[i1];
    const float4 sv2 = sPageVerts[i2];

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
    const int minX = max(int(ceil(minF.x - 0.5f)), 0);
    const int minY = max(int(ceil(minF.y - 0.5f)), 0);
    const int maxX = min(int(floor(maxF.x - 0.5f)), int(GP_VSM_PAGE_SIZE) - 1);
    const int maxY = min(int(floor(maxF.y - 0.5f)), int(GP_VSM_PAGE_SIZE) - 1);
    if (minX > maxX || minY > maxY)
    {
        return;
    }

    const float2 d0 = p2 - p1;
    const float2 d1 = p0 - p2;
    const float2 d2 = p1 - p0;
    const bool tl0 = isVsmTopLeftEdge(p1, p2);
    const bool tl1 = isVsmTopLeftEdge(p2, p0);
    const bool tl2 = isVsmTopLeftEdge(p0, p1);

    const float invArea2 = 1.0f / area2;
    const uint atlasPagesX = max(uPoolParams.x, 1u);
    const uint sliceIndex = uPoolParams.y;
    const uint physPageOriginX = (uRasterParams.x % atlasPagesX) * GP_VSM_PAGE_SIZE;
    const uint physPageOriginY = (uRasterParams.x / atlasPagesX) * GP_VSM_PAGE_SIZE;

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
                    const uint3 poolCoord = uint3(physPageOriginX + uint(px), physPageOriginY + uint(py), sliceIndex);
                    uint prev = 0u;
                    InterlockedMax(gPhysicalPagePool[poolCoord], asuint(depth), prev);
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
