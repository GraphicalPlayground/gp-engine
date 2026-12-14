// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Compute Software Rasterizer for Micropolygons (RND-1102):
//   - `clearCS`: 8x8 lanes per group, zeroes `gSwVisBuffer64` (`uint64_t` buffer, 1 word per pixel).
//   - `mainCS` : 128 lanes per group, dispatched via `dispatchIndirectComputeShader(gSwIndirectArgs, 0 or 16)` (1
//                workgroup per SW-classified cluster from `gSwClusterIndices`, wrapped into Y past 65,535 groups; see
//                `SwRasterArgs.hlsli`). Transforms up to 64 cluster vertices into LDS (snapped to 16.8 fixed point),
//                then rasterizes one triangle per lane with the exact integer rasterizer of `RasterTriangle.hlsli`
//                and writes `((uint64_t)asuint(depth) << 32) | visId` into `gSwVisBuffer64` via lock-free 64-bit
//                `InterlockedMax` (`shaderBufferInt64Atomics`), leveraging Reverse-Z so closer fragments win.

#define GP_VISBUFFER_ENABLE_INT64
#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterArgs.hlsli"

// Pipeline specialization constant (`SwRasterPermutationDomain` in `RasterBins.hpp`):
// `0` = fixed-function opaque (zero UV loads, zero bindless samples); `1` = alpha-masked programmable SW bin.
[[vk::constant_id(0)]] const uint kSpecAlphaMasked = 0u;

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
[[vk::binding(14)]] ByteAddressBuffer gVertexUV0;
[[vk::binding(15)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(16)]] SamplerState gMaterialSampler;
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

// Thread-local triangle alpha-mask interpolation context; completely dead-code eliminated when `kSpecAlphaMasked == 0`.
static float2 gTriP0;
static float2 gTriE10;
static float2 gTriE20;
static float gTriInvArea;
static float3 gTriInvW;
static float2 gTriUv0;
static float2 gTriUv1;
static float2 gTriUv2;
static uint gTriBaseColorSlot;
static float gTriBaseColorAlpha;
static float gTriAlphaCutoff;

/// `RasterTriangle.hlsli` callback: keeps the closest fragment per pixel; `visId` is the triangle's visibility id.
void writeRasterTrianglePixel(uint2 pixel, float depth, uint visId)
{
    if (depth <= 0.0f || depth > 1.0f)
    {
        return;
    }
    if (kSpecAlphaMasked != 0u && gTriAlphaCutoff > 0.0f)
    {
        const float2 p = float2(pixel) + 0.5f - gTriP0;
        const float s1 = (p.x * gTriE20.y - p.y * gTriE20.x) * gTriInvArea;
        const float s2 = (gTriE10.x * p.y - gTriE10.y * p.x) * gTriInvArea;
        const float s0 = 1.0f - s1 - s2;
        const float w0 = s0 * gTriInvW.x;
        const float w1 = s1 * gTriInvW.y;
        const float w2 = s2 * gTriInvW.z;
        const float invSum = 1.0f / max(w0 + w1 + w2, 1.0e-7f);
        const float2 uv = (w0 * gTriUv0 + w1 * gTriUv1 + w2 * gTriUv2) * invSum;
        const float alpha =
            gBindlessTextures[NonUniformResourceIndex(gTriBaseColorSlot)].SampleLevel(gMaterialSampler, uv, 0.0f).a *
            gTriBaseColorAlpha;
        if (alpha < gTriAlphaCutoff)
        {
            return;
        }
    }
    InterlockedMax(gSwVisBuffer64[pixel.y * uRasterParams.x + pixel.x], packVisBuffer64(asuint(depth), visId));
}

#include "/Engine/Shaders/private/virtualgeometry/raster/RasterTriangle.hlsli"

[numthreads(8, 8, 1)]
void clearCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uRasterParams.x || dtid.y >= uRasterParams.y)
    {
        return;
    }
    gSwVisBuffer64[dtid.y * uRasterParams.x + dtid.x] = uint64_t(0);
}

groupshared int2 sVertexSubpixels[GP_MAX_MESHLET_VERTICES];   // Snapped 16.8 screen position (`snapToSubpixel`).
groupshared float2 sVertexDepthW[GP_MAX_MESHLET_VERTICES];     // `x`: Reverse-Z NDC depth, `y`: clip W.
groupshared float2 sVertexUv[GP_MAX_MESHLET_VERTICES];         // UV0; dead-code eliminated when `kSpecAlphaMasked == 0`.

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
    float4 pageUvScaleBias = float4(1.0f, 1.0f, 0.0f, 0.0f);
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
        if (kSpecAlphaMasked != 0u)
        {
            pageUvScaleBias = loadPageUvScaleBias(gGeometryPagePool, pageBase, pageHdr, fixup.localClusterIndex);
        }
    }
    else
    {
        inst = gInstanceData[vc.instanceIndex];
        m = gMeshlets[vc.meshletIndex];
    }

    const uint vertexCount = getMeshletVertexCount(m);
    const uint triangleCount = getMeshletTriangleCount(m);
    const float2 targetSize = float2(float(uRasterParams.x), float(uRasterParams.y));

    // Phase A: Transform all cluster vertices (<= 64) into LDS screen space.
    if (gtid.x < vertexCount)
    {
        float3 localPos;
        if (isPaged)
        {
            localPos = loadPageVertexPosition(gGeometryPagePool, pageBase, pageHdr, pageQuant, m.vertexOffset + gtid.x);
            if (kSpecAlphaMasked != 0u)
            {
                sVertexUv[gtid.x] =
                    loadPageVertexUV0(gGeometryPagePool, pageBase, pageHdr, m.vertexOffset + gtid.x, pageUvScaleBias);
            }
        }
        else
        {
            const uint globalMeshletVertex = inst.meshletRange.z + m.vertexOffset + gtid.x;
            const uint localVertexIndex = gMeshletVertices.Load(globalMeshletVertex * 4u);
            const uint globalVertexIndex = inst.vertexOffsets.x + localVertexIndex;
            localPos = loadVertexPosition(gPositions, globalVertexIndex);
            if (kSpecAlphaMasked != 0u)
            {
                sVertexUv[gtid.x] =
                    loadVertexUV(gVertexUV0, inst.vertexOffsets.z + localVertexIndex, inst.uv0ScaleBias);
            }
        }
        precise const float3 worldPos = transformPoint(xform, localPos);
        const float4 clipPos = mul(uViewProj, float4(worldPos, 1.0f));
        const float invW = (clipPos.w > 1.0e-6f) ? (1.0f / clipPos.w) : 0.0f;
        const float3 ndc = clipPos.xyz * invW;
        const float2 screenPos = float2((ndc.x * 0.5f + 0.5f) * targetSize.x, (0.5f - ndc.y * 0.5f) * targetSize.y);
        sVertexSubpixels[gtid.x] = snapToSubpixel(screenPos);
        sVertexDepthW[gtid.x] = float2(ndc.z, clipPos.w);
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
        i0 = loadMeshletTriangleByte(gMeshletTriangles, triByteBase + 0u);
        i1 = loadMeshletTriangleByte(gMeshletTriangles, triByteBase + 1u);
        i2 = loadMeshletTriangleByte(gMeshletTriangles, triByteBase + 2u);
    }

    // No clipping: `isClusterSwRasterCandidate` keeps near-plane straddling clusters on HW; this guards bad input only.
    const float2 dw0 = sVertexDepthW[i0];
    const float2 dw1 = sVertexDepthW[i1];
    const float2 dw2 = sVertexDepthW[i2];
    if (dw0.y <= 1.0e-6f || dw1.y <= 1.0e-6f || dw2.y <= 1.0e-6f)
    {
        return;
    }

    // In Y-down screen space, CCW front-facing triangles have a negative signed area: cull the positive ones.
    const bool isDoubleSided = (vc.flags & GP_MESHLET_FLAG_DOUBLE_SIDED) != 0u;
    const RasterTriangle tri = setupRasterTriangle(
        int4(0, 0, int(uRasterParams.x), int(uRasterParams.y)),
        sVertexSubpixels[i0],
        sVertexSubpixels[i1],
        sVertexSubpixels[i2],
        float3(dw0.x, dw1.x, dw2.x),
        uRasterParams.z != 0u && !isDoubleSided
    );
    if (!tri.isValid)
    {
        return;
    }
    if (kSpecAlphaMasked != 0u)
    {
        const float invSub = 1.0f / float(kRasterSubpixelsPerPixel);
        const float2 p0 = float2(sVertexSubpixels[i0]) * invSub;
        const float2 p1 = float2(sVertexSubpixels[i1]) * invSub;
        const float2 p2 = float2(sVertexSubpixels[i2]) * invSub;
        gTriP0 = p0;
        gTriE10 = p1 - p0;
        gTriE20 = p2 - p0;
        const float area = gTriE10.x * gTriE20.y - gTriE10.y * gTriE20.x;
        gTriInvArea = (abs(area) > 1.0e-7f) ? (1.0f / area) : 0.0f;
        gTriInvW = float3(1.0f / dw0.y, 1.0f / dw1.y, 1.0f / dw2.y);
        gTriUv0 = sVertexUv[i0];
        gTriUv1 = sVertexUv[i1];
        gTriUv2 = sVertexUv[i2];
        const GpuMaterial mat = gMaterialTable[vc.materialIndex];
        gTriBaseColorSlot = mat.textures0.x;
        gTriBaseColorAlpha = mat.baseColorFactor.a;
        gTriAlphaCutoff = mat.materialParams.z;
    }
    rasterizeTriangle(tri, packVisBufferId(visibleClusterSlot, triId));
}
