// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `VisBufferDerivatives.tests.cpp`: the hardware-raster reference. It pulls the same cluster vertices as
// `visbuffer/VisBufferRaster.hlsl` (`mainVS`, non-paged path) and samples a mip-colored texture with hardware `ddx/ddy`,
// so the analytic derivatives rebuilt by `VisBufferResolve.hlsli` can be compared against real quad derivatives.

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4x4 uViewProj;

// Same convention as `VisBufferRaster.hlsl`: pixel bindings first (1-2 -> pixel slots 0-1), then vertex bindings
// (3-10 -> vertex slots 1-8 after `$Globals` at slot 0).
[[vk::binding(1)]] Texture2D<float4> gMipColorTex;
[[vk::binding(2)]] SamplerState gTrilinearSampler;

[[vk::binding(3)]] ByteAddressBuffer gVertexPositions;
[[vk::binding(4)]] ByteAddressBuffer gVertexUV0;
[[vk::binding(5)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(6)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(7)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(8)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(9)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(10)]] StructuredBuffer<VisibleCluster> gVisibleClusters;

struct HwMipVSInput
{
    uint vertexId : SV_VertexID;
    [[vk::builtin("BaseInstance")]] uint clusterSlot : CLUSTER_SLOT;
};

struct HwMipVSOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

HwMipVSOutput mainVS(HwMipVSInput input)
{
    const VisibleCluster vc = gVisibleClusters[input.clusterSlot];
    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
    const Meshlet m = gMeshlets[vc.meshletIndex];
    const uint triIndex = input.vertexId / 3u;
    const uint corner = input.vertexId - triIndex * 3u;

    const uint triangleByte = instance.meshletRange.w + m.triangleOffset + triIndex * 3u + corner;
    const uint localVert = (gMeshletTriangles.Load(triangleByte & ~3u) >> ((triangleByte & 3u) * 8u)) & 0xFFu;
    const uint meshLocalVertexId = gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + localVert) * 4u);
    const uint4 streams = instance.vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + meshLocalVertexId);

    HwMipVSOutput output;
    output.position = mul(uViewProj, float4(transformPoint(gWorldFromLocal[vc.instanceIndex], position), 1.0f));
    output.uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
    return output;
}

float mainPS(HwMipVSOutput input) : SV_Target0
{
    return gMipColorTex.Sample(gTrilinearSampler, input.uv).x;
}
