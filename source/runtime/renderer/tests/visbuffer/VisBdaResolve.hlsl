// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `VisBufferDerivatives.tests.cpp`: resolves each Visibility Buffer pixel with the shipped
// `VisBufferResolve.hlsli` (BDA triangle fetch + analytic derivatives) and samples a mip-colored texture with
// `SampleGrad()`. The test compares the selected mip against `HwMipRef.hlsl`'s hardware `Sample()`.

#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4x4 uViewProj;
GeometryPoolBda uGeometryPool;
float4 uViewportSize;   // xy: target size in pixels, zw: unused.

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(3)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(4)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(5)]] Texture2D<float4> gMipColorTex;
[[vk::binding(6)]] SamplerState gTrilinearSampler;
[[vk::binding(7)]] RWTexture2D<float> gOutMip;

[numthreads(8, 8, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    const uint2 viewportSize = uint2(uViewportSize.xy);
    if (any(dtid.xy >= viewportSize))
    {
        return;
    }

    const uint visId = gVisibilityBuffer.Load(int3(dtid.xy, 0));
    if (!isVisBufferValid(visId))
    {
        gOutMip[dtid.xy] = -1.0f;
        return;
    }

    const VisibleCluster vc = gVisibleClusters[unpackVisBufferClusterSlot(visId)];
    const VisBufferTriangle tri = fetchVisBufferTriangleBda(
        uGeometryPool,
        gInstanceData[vc.instanceIndex],
        gWorldFromLocal[vc.instanceIndex],
        uViewProj,
        vc.meshletIndex,
        unpackVisBufferTriangleId(visId)
    );
    const VisBufferSurface surface = resolveVisBufferSurface(tri, dtid.xy, uViewportSize.xy);
    gOutMip[dtid.xy] = gMipColorTex.SampleGrad(gTrilinearSampler, surface.uv, surface.uvDdx, surface.uvDdy).x;
}
