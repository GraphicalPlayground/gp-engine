// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer cluster rasterization pass (RND-901):
//   - `mainVS` + `mainPS`:     Universal vertex-pulling indirect cluster draw (`vkCmdDrawIndirectCount`).
//   - `mainMS` + `mainPSMesh`: `VK_EXT_mesh_shader` cluster rasterization (`vkCmdDrawMeshTasksIndirectEXT`).
// Writes a packed 32-bit `R32_UINT` visibility ID `(visibleClusterSlot + 1, triangleId)` alongside Reverse-Z
// `D32_Float` depth for both opaque and alpha-masked clusters (skipping tangent-frame fetches).

#include "GpuScene.hlsli"
#include "VisibilityBuffer.hlsli"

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

float4x4 uViewProj;

// Pixel stage resources (bindings 1-2 -> pixel resource indices 0-1, matching `DepthPrePass.hlsl` / `GBuffer.hlsl`).
[[vk::binding(1)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(2)]] SamplerState gMaterialSampler;
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

// Vertex / mesh stage resources (bindings 3-11 -> vertex/mesh resource indices 1-9 after `$Globals` at index 0).
[[vk::binding(3)]] ByteAddressBuffer gVertexPositions;
[[vk::binding(4)]] ByteAddressBuffer gVertexUV0;
[[vk::binding(5)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(6)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(7)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(8)]] ByteAddressBuffer gMeshletVertices;
[[vk::binding(9)]] ByteAddressBuffer gMeshletTriangles;
[[vk::binding(10)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(11)]] StructuredBuffer<DrawIndirectArgs> gDrawClusterArgs;

uint loadMeshletTriangleByte(uint byteOffset)
{
    const uint word = gMeshletTriangles.Load(byteOffset & ~3u);
    return (word >> ((byteOffset & 3u) * 8u)) & 0xFFu;
}

float4 sampleBindless(uint slot, SamplerState samplerState, float2 uv)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].Sample(samplerState, uv);
}

struct VisVSInput
{
    uint vertexId : SV_VertexID;
    [[vk::builtin("BaseInstance")]] uint clusterSlot : CLUSTER_SLOT;
};

struct VisVSOutput
{
    float4 position                    : SV_Position;
    float2 uv                          : TEXCOORD0;
    nointerpolation uint materialIndex : TEXCOORD1;
    nointerpolation uint visId         : TEXCOORD2;
};

struct VisMSVertex
{
    float4 position                    : SV_Position;
    float2 uv                          : TEXCOORD0;
    nointerpolation uint materialIndex : TEXCOORD1;
};

struct VisMSPrimitive
{
    uint visId : SV_PrimitiveID;
};

VisVSOutput mainVS(VisVSInput input)
{
    const VisibleCluster vc = gVisibleClusters[input.clusterSlot];
    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
    const Meshlet m = gMeshlets[vc.meshletIndex];

    const uint triIndex = input.vertexId / 3u;
    const uint corner = input.vertexId - triIndex * 3u;
    const uint localVert = loadMeshletTriangleByte(instance.meshletRange.w + m.triangleOffset + triIndex * 3u + corner);
    const uint meshLocalVertexId = gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + localVert) * 4u);

    const uint4 streams = instance.vertexOffsets;
    const float3 position = loadVertexPosition(gVertexPositions, streams.x + meshLocalVertexId);

    VisVSOutput output;
    // `precise`: matches `ClusterGeometry.hlsl` and `ClusterVelocity.hlsl` bit-for-bit for `Equal` depth testing.
    precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
    output.position = mul(uViewProj, worldPosition);
    output.uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
    output.materialIndex = vc.materialIndex;
    output.visId = packVisBufferId(input.clusterSlot, triIndex);
    return output;
}

[numthreads(64, 1, 1)]
[outputtopology("triangle")]
void mainMS(
    uint3 groupId : SV_GroupID,
    uint3 gtid : SV_GroupThreadID,
    out vertices VisMSVertex outVerts[GP_MAX_MESHLET_VERTICES],
    out indices uint3 outTris[GP_MAX_MESHLET_TRIANGLES],
    out primitives VisMSPrimitive outPrims[GP_MAX_MESHLET_TRIANGLES]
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

    const uint4 streams = instance.vertexOffsets;
    if (gtid.x < vertCount)
    {
        const uint meshLocalVertexId =
            gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + gtid.x) * 4u);
        const float3 position = loadVertexPosition(gVertexPositions, streams.x + meshLocalVertexId);

        VisMSVertex v;
        precise const float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
        v.position = mul(uViewProj, worldPosition);
        v.uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
        v.materialIndex = vc.materialIndex;
        outVerts[gtid.x] = v;
    }

    for (uint t = gtid.x; t < triCount; t += 64u)
    {
        const uint baseByte = instance.meshletRange.w + m.triangleOffset + t * 3u;
        const uint i0 = loadMeshletTriangleByte(baseByte + 0u);
        const uint i1 = loadMeshletTriangleByte(baseByte + 1u);
        const uint i2 = loadMeshletTriangleByte(baseByte + 2u);
        outTris[t] = uint3(i0, i1, i2);

        VisMSPrimitive prim;
        prim.visId = packVisBufferId(clusterSlot, t);
        outPrims[t] = prim;
    }
}

uint shadeVisBuffer(float2 uv, uint materialIndex, uint visId)
{
    const GpuMaterial material = gMaterialTable[materialIndex];
    if (material.materialParams.z > 0.0f)
    {
        const float alpha = sampleBindless(material.textures0.x, gMaterialSampler, uv).a * material.baseColorFactor.a;
        clip(alpha - material.materialParams.z);
    }
    return visId;
}

uint mainPS(VisVSOutput input) : SV_Target0
{
    return shadeVisBuffer(input.uv, input.materialIndex, input.visId);
}

uint mainPSMesh(VisMSVertex vertex, uint visId : SV_PrimitiveID) : SV_Target0
{
    return shadeVisBuffer(vertex.uv, vertex.materialIndex, visId);
}
