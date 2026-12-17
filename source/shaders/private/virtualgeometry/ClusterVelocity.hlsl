// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Cluster rasterization velocity stage (RND-805):
//   - `mainVS`: Universal baseline vertex-pulling indirect cluster draw (`vkCmdDrawIndirectCount`).
//   - `mainMS`: `VK_EXT_mesh_shader` cluster rasterization (`vkCmdDrawMeshTasksIndirectEXT`).
// Both entry points emit the exact same `VelocityVSOutput` as `Velocity.hlsl` so they pair directly with the existing
// `Velocity.hlsl:mainPS` pixel shader with bit-exact depth/motion-vector parity.

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/culling/DrawIndirectArgs.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

struct VelocityVSOutput
{
    float4 position                    : SV_Position;
    float4 currClip                    : TEXCOORD0;
    float4 prevClip                    : TEXCOORD1;
    float2 uv                          : TEXCOORD2;
    nointerpolation uint materialIndex : TEXCOORD3;
};

float4x4 uJitteredViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;
uint4 uSceneParams;   // x: GPU Scene frame, compared to each payload's lastUpdateFrame (`loadInstancePrevTransform`).

[[vk::binding(1)]] ByteAddressBuffer gVertexPositions;
[[vk::binding(2)]] ByteAddressBuffer gVertexUV0;
[[vk::binding(3)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(4)]] StructuredBuffer<float4> gInstancePayload;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(7)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(8)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(9)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(10)]] StructuredBuffer<DrawIndirectArgs> gDrawClusterArgs;

VelocityVSOutput evaluateClusterVelocityVertex(
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    PackedTransform3x4 prevWorldFromLocal,
    uint meshLocalVertexId
)
{
    const uint4 streams = instance.vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + meshLocalVertexId);

    VelocityVSOutput output;
    // `precise`: matches `ClusterGeometry.hlsl` bit-for-bit for the `Equal` depth test.
    precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
    output.position = mul(uJitteredViewProj, worldPosition);
    output.currClip = mul(uCurrUnjitteredViewProj, worldPosition);
    const float3 prevPosition = loadInstancePrevLocalPosition(
        gInstancePayload, instance.payloadHeader, gVertexPositions, streams.x + meshLocalVertexId, position
    );
    const float3 prevWorldPosition = transformPoint(prevWorldFromLocal, prevPosition);
    output.prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPosition, 1.0f));
    output.uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
    output.materialIndex = instance.materialIndex;
    return output;
}

struct ClusterVSInput
{
    uint vertexId : SV_VertexID;
    [[vk::builtin("BaseInstance")]] uint clusterSlot : CLUSTER_SLOT;
};

VelocityVSOutput mainVS(ClusterVSInput input)
{
    const VisibleCluster vc = gVisibleClusters[input.clusterSlot];
    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
    const PackedTransform3x4 prevWorldFromLocal =
        loadInstancePrevTransform(gInstancePayload, instance.payloadHeader, worldFromLocal, uSceneParams.x);
    const Meshlet m = gMeshlets[vc.meshletIndex];

    const uint triIndex = input.vertexId / 3u;
    const uint corner = input.vertexId - triIndex * 3u;
    const uint localVert = loadMeshletTriangleByte(gMeshletTriangles, instance.meshletRange.w + m.triangleOffset + triIndex * 3u + corner);
    const uint meshLocalVertexId = gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + localVert) * 4u);

    return evaluateClusterVelocityVertex(instance, worldFromLocal, prevWorldFromLocal, meshLocalVertexId);
}

[numthreads(64, 1, 1)]
[outputtopology("triangle")]
void mainMS(
    uint3 groupId : SV_GroupID,
    uint3 gtid : SV_GroupThreadID,
    out vertices VelocityVSOutput outVerts[GP_MAX_MESHLET_VERTICES],
    out indices uint3 outTris[GP_MAX_MESHLET_TRIANGLES]
)
{
    const uint clusterSlot = gDrawClusterArgs[groupId.x].startInstanceLocation;
    const VisibleCluster vc = gVisibleClusters[clusterSlot];
    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
    const PackedTransform3x4 prevWorldFromLocal =
        loadInstancePrevTransform(gInstancePayload, instance.payloadHeader, worldFromLocal, uSceneParams.x);
    const Meshlet m = gMeshlets[vc.meshletIndex];

    const uint vertCount = getMeshletVertexCount(m);
    const uint triCount = getMeshletTriangleCount(m);
    SetMeshOutputCounts(vertCount, triCount);

    if (gtid.x < vertCount)
    {
        const uint meshLocalVertexId =
            gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + gtid.x) * 4u);
        outVerts[gtid.x] =
            evaluateClusterVelocityVertex(instance, worldFromLocal, prevWorldFromLocal, meshLocalVertexId);
    }

    for (uint t = gtid.x; t < triCount; t += 64u)
    {
        const uint baseByte = instance.meshletRange.w + m.triangleOffset + t * 3u;
        const uint i0 = loadMeshletTriangleByte(gMeshletTriangles, baseByte + 0u);
        const uint i1 = loadMeshletTriangleByte(gMeshletTriangles, baseByte + 1u);
        const uint i2 = loadMeshletTriangleByte(gMeshletTriangles, baseByte + 2u);
        outTris[t] = uint3(i0, i1, i2);
    }
}
