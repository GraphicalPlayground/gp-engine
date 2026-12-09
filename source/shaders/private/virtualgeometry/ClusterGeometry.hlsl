// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Cluster rasterization geometry stage (RND-805) for DepthPrePass and GBuffer:
//   - `mainVS`: Universal baseline vertex-pulling indirect cluster draw (`vkCmdDrawIndirectCount`).
//   - `mainMS`: `VK_EXT_mesh_shader` cluster rasterization (`vkCmdDrawMeshTasksIndirectEXT`).
// Both entry points emit the exact same `VSOutput` as `SceneGeometry.hlsli` so they pair directly with the existing
// `DepthPrePass.hlsl:mainPS` and `GBuffer.hlsl:mainPS` pixel shaders with bit-exact depth/attribute parity.

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

struct DrawIndirectArgs
{
    uint vertexCountPerInstance;
    uint instanceCount;
    uint startVertexLocation;
    uint startInstanceLocation;
};

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

struct VSOutput
{
    float4 position                    : SV_Position;
    float3 worldNormal                 : TEXCOORD0;
    float2 uv                          : TEXCOORD1;
    float4 worldTangent                : TEXCOORD2;
    nointerpolation uint materialIndex : TEXCOORD3;
};

float4x4 uViewProj;

[[vk::binding(1)]] ByteAddressBuffer gVertexPositions;
[[vk::binding(2)]] ByteAddressBuffer gVertexTangentFrames;
[[vk::binding(3)]] ByteAddressBuffer gVertexUV0;
[[vk::binding(4)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(7)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(8)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(9)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(10)]] StructuredBuffer<DrawIndirectArgs> gDrawClusterArgs;

uint loadMeshletTriangleByte(uint byteOffset)
{
    const uint word = gMeshletTriangles.Load(byteOffset & ~3u);
    return (word >> ((byteOffset & 3u) * 8u)) & 0xFFu;
}

VSOutput evaluateClusterVertex(
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    uint meshLocalVertexId
)
{
    const uint4 streams = instance.vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + meshLocalVertexId);
    const TangentFrame frame = loadVertexTangentFrame(gVertexTangentFrames, streams.y + meshLocalVertexId);

    VSOutput output;
    // `precise`: matches `ClusterVelocity.hlsl` bit-for-bit for the `Equal` depth test.
    precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
    output.position = mul(uViewProj, worldPosition);
    output.worldNormal = transformVector(worldFromLocal, frame.normal);
    output.worldTangent = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
    output.uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
    output.materialIndex = instance.materialIndex;
    return output;
}

struct ClusterVSInput
{
    uint vertexId : SV_VertexID;
    [[vk::builtin("BaseInstance")]] uint clusterSlot : CLUSTER_SLOT;
};

VSOutput mainVS(ClusterVSInput input)
{
    const VisibleCluster vc = gVisibleClusters[input.clusterSlot];
    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
    const Meshlet m = gMeshlets[vc.meshletIndex];

    const uint triIndex = input.vertexId / 3u;
    const uint corner = input.vertexId - triIndex * 3u;
    const uint localVert = loadMeshletTriangleByte(instance.meshletRange.w + m.triangleOffset + triIndex * 3u + corner);
    const uint meshLocalVertexId = gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + localVert) * 4u);

    return evaluateClusterVertex(instance, worldFromLocal, meshLocalVertexId);
}

[numthreads(64, 1, 1)]
[outputtopology("triangle")]
void mainMS(
    uint3 groupId : SV_GroupID,
    uint3 gtid : SV_GroupThreadID,
    out vertices VSOutput outVerts[GP_MAX_MESHLET_VERTICES],
    out indices uint3 outTris[GP_MAX_MESHLET_TRIANGLES]
)
{
    const uint clusterSlot = gDrawClusterArgs[groupId.x].startInstanceLocation;
    const VisibleCluster vc = gVisibleClusters[clusterSlot];
    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
    const Meshlet m = gMeshlets[vc.meshletIndex];

    const uint vertCount = getMeshletVertexCount(m);
    const uint triCount = getMeshletTriangleCount(m);
    SetMeshOutputCounts(vertCount, triCount);

    if (gtid.x < vertCount)
    {
        const uint meshLocalVertexId =
            gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + gtid.x) * 4u);
        outVerts[gtid.x] = evaluateClusterVertex(instance, worldFromLocal, meshLocalVertexId);
    }

    for (uint t = gtid.x; t < triCount; t += 64u)
    {
        const uint baseByte = instance.meshletRange.w + m.triangleOffset + t * 3u;
        const uint i0 = loadMeshletTriangleByte(baseByte + 0u);
        const uint i1 = loadMeshletTriangleByte(baseByte + 1u);
        const uint i2 = loadMeshletTriangleByte(baseByte + 2u);
        outTris[t] = uint3(i0, i1, i2);
    }
}
