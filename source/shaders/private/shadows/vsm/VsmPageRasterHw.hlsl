// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Shadow Map hardware cluster rasterizer into 128x128 page space (P4.4):
//   `mainVS` pulls meshlet triangles from `gPositions`/`gMeshlets`/`gMeshletVertices`/`gMeshletTriangles` and projects
//   them using the dirty page's zoomed view-projection matrix (`uPageViewProj`, NDC `[-1, 1]^2` = one 128x128 page).
//   `mainPS` merges Reverse-Z fragment depth into `VSM.PhysicalPagePool` (`RWTexture2DArray<uint>`) via lock-free
//   `InterlockedMax`, matching the SW compute rasterizer (`VsmRasterShadow.hlsl`) so HW and SW clusters write into the
//   exact same physical page slot without locks.

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/shadows/vsm/VirtualShadowMaps.hlsli"

float4x4 uPageViewProj;
uint4 uPageParams;   // x: physicalPageIndex, y: atlasPagesX, z: sliceIndex (0=dynamic, 1=static), w: clusterIndex.

// Vertex stage resources (bindings 1-4 -> VS resource indices 1-4 after `$Globals` at index 0).
[[vk::binding(1)]] ByteAddressBuffer gPositions;
[[vk::binding(2)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(3)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(4)]] ByteAddressBuffer gMeshletTriangles;
// Pixel stage resource (binding 5 -> PS resource index 1 after `$Globals` at index 0).
[[vk::binding(5)]] RWTexture2DArray<uint> gPhysicalPagePool;

struct VsmHwVsOutput
{
    float4 position : SV_Position;
};

uint loadVsmHwTriangleByte(uint byteOffset)
{
    const uint alignedWord = gMeshletTriangles.Load(byteOffset & ~3u);
    const uint shift = (byteOffset & 3u) * 8u;
    return (alignedWord >> shift) & 0xFFu;
}

VsmHwVsOutput mainVS(uint vertexId : SV_VertexID)
{
    VsmHwVsOutput output;
    const Meshlet m = gMeshlets[uPageParams.w];
    const uint triIdx = vertexId / 3u;
    const uint corner = vertexId - triIdx * 3u;
    if (triIdx >= getMeshletTriangleCount(m))
    {
        output.position = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return output;
    }

    const uint localVert = loadVsmHwTriangleByte(m.triangleOffset + triIdx * GP_MESHLET_TRIANGLE_STRIDE + corner);
    const uint globalVert = gMeshletVertices.Load((m.vertexOffset + localVert) * 4u);
    const float3 worldPos = loadVertexPosition(gPositions, globalVert);
    output.position = mul(uPageViewProj, float4(worldPos, 1.0f));
    return output;
}

void mainPS(VsmHwVsOutput input)
{
    const uint2 localPx = uint2(input.position.xy);
    if (localPx.x >= GP_VSM_PAGE_SIZE || localPx.y >= GP_VSM_PAGE_SIZE)
    {
        return;
    }

    const float depth = input.position.z;
    if (depth > 0.0f && depth <= 1.0f)
    {
        const uint atlasPagesX = max(uPageParams.y, 1u);
        const uint3 poolCoord = vsmPhysicalPageTexelCoord(uPageParams.x, localPx, atlasPagesX, uPageParams.z);
        uint prev = 0u;
        InterlockedMax(gPhysicalPagePool[poolCoord], asuint(depth), prev);
    }
}
