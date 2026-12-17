// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer cluster rasterization pass (RND-901):
//   - `mainVS` + `mainPS`:     Universal vertex-pulling indirect cluster draw (`vkCmdDrawIndirectCount`).
//   - `mainMS` + `mainPSMesh`: `VK_EXT_mesh_shader` cluster rasterization (`vkCmdDrawMeshTasksIndirectEXT`).
// Writes a packed 32-bit `R32_UINT` visibility ID `(visibleClusterSlot + 1, triangleId)` alongside Reverse-Z
// `D32_Float` depth for both opaque and alpha-masked clusters (skipping tangent-frame fetches).
//
// Compiled materials (P8.1): the host builds `mainVS` / `mainMS` / `mainPS` / `mainPSMesh` again per masked or WPO
// material shader with `GP_COMPILED_MATERIAL=1`. Such a build draws the `Compiled` raster bin, which holds every
// compiled shader's clusters: it culls the clusters of other shaders, offsets vertices by the material's world position
// offset, and alpha-tests with the material's opacity.
#if !defined(GP_COMPILED_MATERIAL)
    #define GP_COMPILED_MATERIAL 0
#endif

#if defined(GP_VISBUFFER_UNIFIED_64)
#define GP_VISBUFFER_ENABLE_INT64
#endif
#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/culling/DrawIndirectArgs.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

float4x4 uViewProj;
#if defined(GP_VISBUFFER_UNIFIED_64) || GP_COMPILED_MATERIAL
uint4 uTargetSize;   // x: width, y: height (unified 64-bit target); compiled materials: z: `MaterialShaderId`, w: time.
#endif

// Pixel stage resources (bindings 1-2 -> pixel resource indices 0-1, matching `DepthPrePass.hlsl` / `GBuffer.hlsl`).
[[vk::binding(1)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(2)]] SamplerState gMaterialSampler;
#if defined(GP_VISBUFFER_UNIFIED_64)
[[vk::binding(15)]] RWStructuredBuffer<uint64_t> gUnifiedVisBuffer64;
#endif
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
[[vk::binding(12)]] ByteAddressBuffer gGeometryPagePool;
[[vk::binding(13)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(14)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;

#if GP_COMPILED_MATERIAL
[[vk::binding(16)]] ByteAddressBuffer gMaterialParameters;
    #include GP_COMPILED_MATERIAL_HEADER


/// True when the cluster's material uses the shader this draw rasterizes (the bin mixes every compiled shader).
bool isCompiledRasterCluster(VisibleCluster vc)
{
    return gMaterialTable[vc.materialIndex].reserved.y == uTargetSize.z;
}

/// Runs the material's vertex stage at one vertex: applies its world position offset and returns its outputs.
MaterialVertexOutputs evaluateCompiledRasterVertex(uint materialIndex, float2 uv, inout float3 worldPosition)
{
    MaterialVertexParameters parameters;
    parameters.worldPosition = worldPosition;
    parameters.texCoord = uv;
    parameters.vertexColor = float4(1.0f, 1.0f, 1.0f, 1.0f);   // VisBuffer has no vertex color yet.
    parameters.time = asfloat(uTargetSize.w);
    parameters.parameterOffset = gMaterialTable[materialIndex].reserved.x;
    MaterialVertexOutputs outputs = getDefaultMaterialVertexOutputs();
    evaluateMaterialVertex(parameters, outputs);
    #if GP_MATERIAL_WPO
    worldPosition += outputs.worldPositionOffset;
    #endif
    return outputs;
}
#endif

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
#if GP_COMPILED_MATERIAL
    float3 worldPosition               : TEXCOORD3;
    nointerpolation float time         : TEXCOORD4;
    float4 interpolators[GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE] : TEXCOORD5;
#endif
};

struct VisMSVertex
{
    float4 position                    : SV_Position;
    float2 uv                          : TEXCOORD0;
    nointerpolation uint materialIndex : TEXCOORD1;
#if GP_COMPILED_MATERIAL
    float3 worldPosition               : TEXCOORD2;
    nointerpolation float time         : TEXCOORD3;
    float4 interpolators[GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE] : TEXCOORD4;
#endif
};

struct VisMSPrimitive
{
    uint visId : SV_PrimitiveID;
};

VisVSOutput mainVS(VisVSInput input)
{
    const VisibleCluster vc = gVisibleClusters[input.clusterSlot];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
    const uint triIndex = input.vertexId / 3u;
    const uint corner = input.vertexId - triIndex * 3u;

    float3 position;
    float2 uv;
    uint triCount;
    if ((vc.flags & GP_VISIBLE_CLUSTER_FLAG_PAGED) != 0u)
    {
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        const PageResidencyEntry res = gPageResidencyTable[fixup.pageIndex];
        const uint pageBase = res.byteOffset;
        const ClusterPageHeader hdr = loadClusterPageHeader(gGeometryPagePool, pageBase);
        const Meshlet m = loadPageMeshlet(gGeometryPagePool, pageBase, hdr, fixup.localClusterIndex);
        triCount = getMeshletTriangleCount(m);
        const ClusterPositionQuantization quant =
            loadPageQuantization(gGeometryPagePool, pageBase, hdr, fixup.localClusterIndex);
        const float4 uvScaleBias = loadPageUvScaleBias(gGeometryPagePool, pageBase, hdr, fixup.localClusterIndex);
        const uint localVert =
            loadPageTriangleByte(gGeometryPagePool, pageBase, hdr, m.triangleOffset + triIndex * 3u + corner);
        const uint pageVert = m.vertexOffset + localVert;
        position = loadPageVertexPosition(gGeometryPagePool, pageBase, hdr, quant, pageVert);
        uv = loadPageVertexUV0(gGeometryPagePool, pageBase, hdr, pageVert, uvScaleBias);
    }
    else
    {
        const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
        const Meshlet m = gMeshlets[vc.meshletIndex];
        triCount = getMeshletTriangleCount(m);
        const uint localVert = loadMeshletTriangleByte(gMeshletTriangles, instance.meshletRange.w + m.triangleOffset + triIndex * 3u + corner);
        const uint meshLocalVertexId = gMeshletVertices.Load((instance.meshletRange.z + m.vertexOffset + localVert) * 4u);
        const uint4 streams = instance.vertexOffsets;
        position = loadVertexPosition(gVertexPositions, streams.x + meshLocalVertexId);
        uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
    }

    VisVSOutput output;
    // `precise`: matches `ClusterGeometry.hlsl` and `ClusterVelocity.hlsl` bit-for-bit for `Equal` depth testing.
    precise float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
#if GP_COMPILED_MATERIAL
    const MaterialVertexOutputs materialOutputs =
        evaluateCompiledRasterVertex(vc.materialIndex, uv, worldPosition.xyz);
    output.worldPosition = worldPosition.xyz;
    output.time = asfloat(uTargetSize.w);
    output.interpolators = materialOutputs.interpolators;
#endif
    output.position = mul(uViewProj, worldPosition);
#if GP_COMPILED_MATERIAL
    // Another compiled shader's cluster, or a corner past the meshlet (SW clusters are drawn at full size): a NaN
    // position makes the rasterizer drop the triangle.
    if (!isCompiledRasterCluster(vc) || triIndex >= triCount)
    {
        output.position = asfloat(0x7FC00000u).xxxx;
    }
#endif
    output.uv = uv;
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
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[vc.instanceIndex];
#if GP_COMPILED_MATERIAL
    if (!isCompiledRasterCluster(vc))
    {
        SetMeshOutputCounts(0u, 0u);   // Uniform per group: one cluster, one material.
        return;
    }
#endif

    if ((vc.flags & GP_VISIBLE_CLUSTER_FLAG_PAGED) != 0u)
    {
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        const PageResidencyEntry res = gPageResidencyTable[fixup.pageIndex];
        const uint pageBase = res.byteOffset;
        const ClusterPageHeader hdr = loadClusterPageHeader(gGeometryPagePool, pageBase);
        const Meshlet m = loadPageMeshlet(gGeometryPagePool, pageBase, hdr, fixup.localClusterIndex);
        const ClusterPositionQuantization quant =
            loadPageQuantization(gGeometryPagePool, pageBase, hdr, fixup.localClusterIndex);
        const float4 uvScaleBias = loadPageUvScaleBias(gGeometryPagePool, pageBase, hdr, fixup.localClusterIndex);

        const uint vertCount = getMeshletVertexCount(m);
        const uint triCount = getMeshletTriangleCount(m);
        SetMeshOutputCounts(vertCount, triCount);

        if (gtid.x < vertCount)
        {
            const uint pageVert = m.vertexOffset + gtid.x;
            const float3 position = loadPageVertexPosition(gGeometryPagePool, pageBase, hdr, quant, pageVert);

            VisMSVertex v;
            precise float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
            v.uv = loadPageVertexUV0(gGeometryPagePool, pageBase, hdr, pageVert, uvScaleBias);
#if GP_COMPILED_MATERIAL
            const MaterialVertexOutputs materialOutputs =
                evaluateCompiledRasterVertex(vc.materialIndex, v.uv, worldPosition.xyz);
            v.worldPosition = worldPosition.xyz;
            v.time = asfloat(uTargetSize.w);
            v.interpolators = materialOutputs.interpolators;
#endif
            v.position = mul(uViewProj, worldPosition);
            v.materialIndex = vc.materialIndex;
            outVerts[gtid.x] = v;
        }

        for (uint t = gtid.x; t < triCount; t += 64u)
        {
            const uint baseByte = m.triangleOffset + t * 3u;
            const uint i0 = loadPageTriangleByte(gGeometryPagePool, pageBase, hdr, baseByte + 0u);
            const uint i1 = loadPageTriangleByte(gGeometryPagePool, pageBase, hdr, baseByte + 1u);
            const uint i2 = loadPageTriangleByte(gGeometryPagePool, pageBase, hdr, baseByte + 2u);
            outTris[t] = uint3(i0, i1, i2);

            VisMSPrimitive prim;
            prim.visId = packVisBufferId(clusterSlot, t);
            outPrims[t] = prim;
        }
        return;
    }

    const SceneInstanceData instance = gInstanceData[vc.instanceIndex];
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
        precise float4 worldPosition = float4(transformPoint(worldFromLocal, position), 1.0f);
        v.uv = loadVertexUV(gVertexUV0, streams.z + meshLocalVertexId, instance.uv0ScaleBias);
#if GP_COMPILED_MATERIAL
        const MaterialVertexOutputs materialOutputs =
            evaluateCompiledRasterVertex(vc.materialIndex, v.uv, worldPosition.xyz);
        v.worldPosition = worldPosition.xyz;
        v.time = asfloat(uTargetSize.w);
        v.interpolators = materialOutputs.interpolators;
#endif
        v.position = mul(uViewProj, worldPosition);
        v.materialIndex = vc.materialIndex;
        outVerts[gtid.x] = v;
    }

    for (uint t = gtid.x; t < triCount; t += 64u)
    {
        const uint baseByte = instance.meshletRange.w + m.triangleOffset + t * 3u;
        const uint i0 = loadMeshletTriangleByte(gMeshletTriangles, baseByte + 0u);
        const uint i1 = loadMeshletTriangleByte(gMeshletTriangles, baseByte + 1u);
        const uint i2 = loadMeshletTriangleByte(gMeshletTriangles, baseByte + 2u);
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

#if GP_COMPILED_MATERIAL
/// Alpha-tests a compiled masked material with its own opacity (hardware derivatives seed the dual inputs).
uint shadeCompiledVisBuffer(
    float2 uv,
    float3 worldPosition,
    float time,
    float4 interpolators[GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE],
    uint materialIndex,
    uint visId
)
{
    #if GP_MATERIAL_MASKED
    const GpuMaterial material = gMaterialTable[materialIndex];
    MaterialPixelParameters parameters;
    parameters.texCoord = makeDual(uv, ddx(uv), ddy(uv));
    parameters.worldPosition = makeDual(worldPosition, ddx(worldPosition), ddy(worldPosition));
    parameters.vertexColor = dualConstant(float4(1.0f, 1.0f, 1.0f, 1.0f));
    [unroll] for (uint k = 0u; k < GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE; ++k)
    {
        parameters.interpolators[k] = makeDual(interpolators[k], ddx(interpolators[k]), ddy(interpolators[k]));
    }
    parameters.time = time;
    parameters.parameterOffset = material.reserved.x;
    parameters.textureMipBias = 0.0f;
    MaterialPixelOutputs outputs = getDefaultMaterialPixelOutputs();
    evaluateMaterialPixel(parameters, outputs);
    clip(outputs.opacity - material.materialParams.z);
    #endif
    return visId;
}

uint mainPS(VisVSOutput input) : SV_Target0
{
    return shadeCompiledVisBuffer(
        input.uv, input.worldPosition, input.time, input.interpolators, input.materialIndex, input.visId
    );
}
#else
uint mainPS(VisVSOutput input) : SV_Target0
{
    return shadeVisBuffer(input.uv, input.materialIndex, input.visId);
}
#endif

/// Fixed-function opaque pixel shader (P3.7): no `clip()`, no material table or bindless fetch, full hardware Early-Z.
uint mainPSOpaque(VisVSOutput input) : SV_Target0
{
    return input.visId;
}

uint mainPSMesh(VisMSVertex vertex, uint visId : SV_PrimitiveID) : SV_Target0
{
#if GP_COMPILED_MATERIAL
    return shadeCompiledVisBuffer(
        vertex.uv, vertex.worldPosition, vertex.time, vertex.interpolators, vertex.materialIndex, visId
    );
#else
    return shadeVisBuffer(vertex.uv, vertex.materialIndex, visId);
#endif
}

/// Fixed-function opaque mesh pixel shader (P3.7): no `clip()`, no material table or bindless fetch, full Early-Z.
uint mainPSMeshOpaque(VisMSVertex vertex, uint visId : SV_PrimitiveID) : SV_Target0
{
    return visId;
}

#if defined(GP_VISBUFFER_UNIFIED_64)
/// Unified 64-bit atomic HW+SW Visibility Buffer pixel shader (`NG-403`): writes
/// `((uint64_t)asuint(depth) << 32) | visId` directly into the shared `gUnifiedVisBuffer64` buffer via lock-free
/// `InterlockedMax`, allowing HW and SW rasterizers to share one depth/visibility buffer without a separate
/// `VisBufferMerge` pass.
void mainPSUnified(VisVSOutput input)
{
    const uint visId = shadeVisBuffer(input.uv, input.materialIndex, input.visId);
    const uint2 coord = uint2(input.position.xy);
    if (coord.x < uTargetSize.x && coord.y < uTargetSize.y && input.position.z > 0.0f && input.position.z <= 1.0f)
    {
        const uint64_t packed64 = packVisBuffer64(asuint(input.position.z), visId);
        InterlockedMax(gUnifiedVisBuffer64[coord.y * uTargetSize.x + coord.x], packed64);
    }
}

void mainPSMeshUnified(VisMSVertex vertex, uint visId : SV_PrimitiveID)
{
    const uint resolvedVisId = shadeVisBuffer(vertex.uv, vertex.materialIndex, visId);
    const uint2 coord = uint2(vertex.position.xy);
    if (coord.x < uTargetSize.x && coord.y < uTargetSize.y && vertex.position.z > 0.0f && vertex.position.z <= 1.0f)
    {
        const uint64_t packed64 = packVisBuffer64(asuint(vertex.position.z), resolvedVisId);
        InterlockedMax(gUnifiedVisBuffer64[coord.y * uTargetSize.x + coord.x], packed64);
    }
}
#endif
