// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `RayTracingScene.tests.cpp`: traces one inline ray against the bindless TLAS, rebuilds the hit with the
// shipped `RayHitFetch.hlsli` (BDA vertex fetch + interpolation), and writes the hit identity plus base material terms.

#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"

/// Mirrors `RayHitEvalOutputGpu` (64 bytes).
struct RayHitEvalOutput
{
    uint hit;
    uint instanceId;
    uint primitiveId;
    float tHit;
    float4 albedoAlpha;
    float4 worldNormalRoughness;
    float4 uvMetallicAo;
};

// `$Globals` mirrors `RayHitTestParamsGpu` (128 bytes).
GeometryPoolBda poolBda;
float3 rayOrigin;
uint tlasIndex;
float3 rayDir;
uint samplerIndex;   // Bindless sampler slot; `0xFFFFFFFF` skips the base color texture.

[[vk::binding(1)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(2)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(3)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(4)]] RWStructuredBuffer<RayHitEvalOutput> gOutEval;

// Bindless heap (set 5, `VulkanBindlessDescriptorManager::Binding`): samplers, sampled images, acceleration structures.
[[vk::binding(0, 5)]] SamplerState gBindlessSamplers[];
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];
[[vk::binding(6, 5)]] RaytracingAccelerationStructure gTLAS[];

[numthreads(1, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid != uint3(0u, 0u, 0u)))
    {
        return;
    }

    RayDesc ray;
    ray.Origin = rayOrigin;
    ray.Direction = rayDir;
    ray.TMin = 1e-3f;
    ray.TMax = 1000.0f;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(gTLAS[NonUniformResourceIndex(tlasIndex)], RAY_FLAG_FORCE_OPAQUE, 0xFFu, ray);
    q.Proceed();

    RayHitEvalOutput result = (RayHitEvalOutput)0;
    result.instanceId = 0xFFFFFFFFu;
    result.primitiveId = 0xFFFFFFFFu;
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        // The BLAS holds one geometry per LOD 0 section, and each section owns the next draw slot.
        const uint instanceId = q.CommittedInstanceID() + q.CommittedGeometryIndex();
        const uint primitiveId = getCommittedRayHitPrimitiveIndex(q);
        const SceneInstanceData instance = gInstanceData[instanceId];
        const RayHitSurface surface = reconstructRayHitSurfaceBda(
            poolBda,
            instance,
            gWorldFromLocal[instanceId],
            primitiveId,
            q.CommittedTriangleBarycentrics(),
            false
        );

        const GpuMaterial material = gMaterialTable[surface.materialIndex];
        float4 albedo = material.baseColorFactor;
        const uint baseColorSlot = material.textures0.x;
        if (baseColorSlot != kRayHitInvalidTextureIndex && samplerIndex != kRayHitInvalidTextureIndex)
        {
            albedo *= gBindlessTextures[NonUniformResourceIndex(baseColorSlot)].SampleLevel(
                gBindlessSamplers[NonUniformResourceIndex(samplerIndex)],
                surface.uv,
                0.0f
            );
        }

        result.hit = 1u;
        result.instanceId = instanceId;
        result.primitiveId = primitiveId;
        result.tHit = q.CommittedRayT();
        result.albedoAlpha = albedo;
        result.worldNormalRoughness = float4(surface.worldNormal, material.materialParams.y);
        result.uvMetallicAo = float4(surface.uv, material.materialParams.x, material.emissiveOcclusion.w);
    }
    gOutEval[0] = result;
}
