// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Virtual Geometry GPU Inspection pass (P3.9):
//   1. Resolves the picked pixel `(pickX, pickY)` from `gVisibilityBuffer` into cluster, triangle, instance, DAG group,
//      streaming page, physical slot, material/shading bin, raster bin, LOD level, and HW/SW path.
//   2. Accumulates a full-frame hierarchy/LOD-depth pixel histogram in `gOutInspect[16..31]` using groupshared
//      aggregation (at most 16 global atomics per 8x8 tile).
//   3. Optionally prints a viewport crosshair and compact `C/G/P/I` readout via `ShaderPrint` (P2.8).

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/Shaders/private/debug/ShaderPrint.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/raster/RasterBinCommon.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

uint4 uDimensions;   // x: width, y: height, z: pickX, w: pickY.
uint4 uFlags;        // x: enableShaderPrint, y: hasPageFixups, zw: unused.

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(3)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(4)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;
[[vk::binding(5)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(6)]] RWStructuredBuffer<uint> gOutInspect;
[[vk::binding(7)]] RWStructuredBuffer<uint> gShaderPrint;

static const uint kMaxLodBuckets = 16u;
static const uint kHistogramWordOffset = 16u;
static const uint kInvalidId = 0xFFFFFFFFu;

groupshared uint sLodHist[kMaxLodBuckets];

[numthreads(8, 8, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex)
{
    if (groupIndex < kMaxLodBuckets)
    {
        sLodHist[groupIndex] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint width = uDimensions.x;
    const uint height = uDimensions.y;
    const bool inBounds = (dtid.x < width) && (dtid.y < height);
    const bool isPickPixel = inBounds && (dtid.x == uDimensions.z) && (dtid.y == uDimensions.w);

    if (inBounds)
    {
        const uint visId = gVisibilityBuffer.Load(int3(int(dtid.x), int(dtid.y), 0));
        if (isVisBufferValid(visId))
        {
            const uint clusterSlot = unpackVisBufferClusterSlot(visId);
            const VisibleCluster vc = gVisibleClusters[clusterSlot];
            const uint lodLevel = getVisibleClusterLodLevel(vc.flags);
            const uint bucket = min(lodLevel, kMaxLodBuckets - 1u);
            InterlockedAdd(sLodHist[bucket], 1u);

            if (isPickPixel)
            {
                const uint triId = unpackVisBufferTriangleId(visId);
                uint groupIdx = kInvalidId;
                uint pageIdx = kInvalidId;
                uint physSlot = kInvalidId;
                uint pageFlags = 0u;
                if (uFlags.y != 0u)
                {
                    const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
                    if (fixup.pageIndex != GP_CLUSTER_PAGE_INVALID_INDEX)
                    {
                        groupIdx = fixup.groupIndex;
                        pageIdx = fixup.pageIndex;
                        const PageResidencyEntry res = gPageResidencyTable[pageIdx];
                        physSlot = res.physicalSlot;
                        pageFlags = res.flags;
                    }
                }
                const uint rasterBin = classifyClusterRasterBin(vc, gMaterialTable);
                const uint isSw = ((vc.flags & GP_VISIBLE_CLUSTER_FLAG_SW_RASTER) != 0u) ? 1u : 0u;

                gOutInspect[0u] = 1u;
                gOutInspect[1u] = dtid.x;
                gOutInspect[2u] = dtid.y;
                gOutInspect[3u] = visId;
                gOutInspect[4u] = clusterSlot;
                gOutInspect[5u] = triId;
                gOutInspect[6u] = vc.instanceIndex;
                gOutInspect[7u] = vc.meshletIndex;
                gOutInspect[8u] = groupIdx;
                gOutInspect[9u] = pageIdx;
                gOutInspect[10u] = physSlot;
                gOutInspect[11u] = pageFlags;
                gOutInspect[12u] = vc.materialIndex;
                gOutInspect[13u] = rasterBin;
                gOutInspect[14u] = lodLevel;
                gOutInspect[15u] = isSw;

                if (uFlags.x != 0u)
                {
                    const float4 hudColor = float4(1.0f, 0.92f, 0.25f, 1.0f);
                    const uint2 cell = uint2(dtid.x / kShaderPrintCellSize, dtid.y / kShaderPrintCellSize);
                    // Crosshair '+' at picked cell and compact 'C:<slot> L:<lod> M:<mat>' readout next to it.
                    shaderPrintChar(gShaderPrint, cell, 43u, float4(1.0f, 0.25f, 0.25f, 1.0f));
                    uint2 cursor = uint2(cell.x + 2u, cell.y);
                    cursor = shaderPrintChar(gShaderPrint, cursor, 67u, hudColor);   // 'C'
                    cursor = shaderPrintChar(gShaderPrint, cursor, 58u, hudColor);   // ':'
                    cursor = shaderPrintUint(gShaderPrint, cursor, clusterSlot, hudColor);
                    cursor = shaderPrintChar(gShaderPrint, cursor, 32u, hudColor);
                    cursor = shaderPrintChar(gShaderPrint, cursor, 76u, hudColor);   // 'L'
                    cursor = shaderPrintChar(gShaderPrint, cursor, 58u, hudColor);   // ':'
                    cursor = shaderPrintUint(gShaderPrint, cursor, lodLevel, hudColor);
                    cursor = shaderPrintChar(gShaderPrint, cursor, 32u, hudColor);
                    cursor = shaderPrintChar(gShaderPrint, cursor, 73u, hudColor);   // 'I'
                    cursor = shaderPrintChar(gShaderPrint, cursor, 58u, hudColor);   // ':'
                    shaderPrintUint(gShaderPrint, cursor, vc.instanceIndex, hudColor);
                }
            }
        }
        else if (isPickPixel)
        {
            gOutInspect[0u] = 0u;
            gOutInspect[1u] = dtid.x;
            gOutInspect[2u] = dtid.y;
            gOutInspect[8u] = kInvalidId;
            gOutInspect[9u] = kInvalidId;
            gOutInspect[10u] = kInvalidId;
        }
    }

    GroupMemoryBarrierWithGroupSync();
    if (groupIndex < kMaxLodBuckets)
    {
        const uint count = sLodHist[groupIndex];
        if (count != 0u)
        {
            InterlockedAdd(gOutInspect[kHistogramWordOffset + groupIndex], count);
        }
    }
}
