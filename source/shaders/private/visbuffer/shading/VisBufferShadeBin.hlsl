// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Per-material pixel-binned Visibility Buffer compute shading pass (P3.6):
// Dispatched indirectly once per active material bin (bin 0 = sky, bin `1 + materialIndex` = material) using the
// compacted pixel list (`gShadingBinMeta` + `gShadingBinPixels`) produced by `ShadingBinBuild.hlsl`.
// Feature toggles are specialized via Vulkan `[[vk::constant_id(0..4)]]` (`ShadingBinFeatureDomain`), eliminating
// sky/emissive/paged runtime branches per material permutation while keeping a single compiled SPIR-V module.

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"
#include "/Engine/Shaders/private/visbuffer/shading/ShadingBinCommon.hlsli"

// Pipeline specialization constants (`ShadingBinFeatureDomain` in `ShadingBins.hpp`).
// Defaults keep an unspecialized reflection compile with all bindings alive.
[[vk::constant_id(0)]] const uint kSpecIsSky = 0u;
[[vk::constant_id(1)]] const uint kSpecHasEmissive = 1u;
[[vk::constant_id(2)]] const uint kSpecHasExtendedPbr = 1u;
[[vk::constant_id(3)]] const uint kSpecHasPagedGeometry = 1u;
[[vk::constant_id(4)]] const uint kSpecFallbackMaterial = 0u;

float4x4 uViewProj;
float4x4 uInvViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;
CascadeShadowParams uCascadeShadow;   // `params.w`: SkyIBL quadrant texels.
float4 uCameraPosition;               // xyz: eye, w: ambient intensity.
uint4 uTargetSize;                    // xy: target width and height in pixels.
uint4 uShadeParams;                   // x: active shading bin index, z: GPU Scene frame, yw: unused.
GeometryPoolBda uGeometryPool;
LightGridParams uLightGrid;

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(3)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(4)]] StructuredBuffer<float4> gInstancePayload;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(7)]] StructuredBuffer<ShadingBinMeta> gShadingBinMeta;
[[vk::binding(8)]] StructuredBuffer<uint> gShadingBinPixels;
[[vk::binding(9)]] StructuredBuffer<uint2> gLightGridCells;
[[vk::binding(10)]] Texture2D<float> gShadowCascade0;
[[vk::binding(11)]] Texture2D<float> gShadowCascade1;
[[vk::binding(12)]] Texture2D<float> gShadowCascade2;
[[vk::binding(13)]] Texture2D<float> gShadowCascade3;
[[vk::binding(14)]] Texture2D<float4> gSSAO;
[[vk::binding(15)]] Texture2D<float4> gSkyIBL;
[[vk::binding(16)]] SamplerState gMaterialSampler;
[[vk::binding(17)]] SamplerState gLinearClampSampler;
[[vk::binding(18)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSceneColor;
[[vk::binding(19)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gAovBaseColor;
[[vk::binding(20)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gAovWorldNormal;
[[vk::binding(21)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gAovRoughnessMetallic;
[[vk::binding(22)]] [[vk::image_format("r32f")]] RWTexture2D<float> gAovLinearDepth;
[[vk::binding(23)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> gAovMotionVectors;
[[vk::binding(24)]] ByteAddressBuffer gGeometryPagePool;
[[vk::binding(25)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(26)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;
[[vk::binding(27)]] StructuredBuffer<uint> gLightGridIndices;
[[vk::binding(28)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(29)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gAovEmissive;
[[vk::binding(30)]] Texture2D<float> gVsmShadowMask;
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

float4 sampleBindlessGrad(uint slot, float2 uv, float2 ddxUv, float2 ddyUv)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].SampleGrad(gMaterialSampler, uv, ddxUv, ddyUv);
}

[numthreads(kShadingBinShadeGroupSize, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint groupThreadIndex : SV_GroupIndex)
{
    const uint activeBin = uShadeParams.x;
    const ShadingBinMeta meta = gShadingBinMeta[activeBin];
    const uint localPixelIdx = getShadingBinLinearPixelIndex(groupId, groupThreadIndex);
    if (localPixelIdx >= meta.pixelCount)
    {
        return;
    }

    const uint2 pixel = unpackShadingBinPixel(gShadingBinPixels[meta.pixelOffset + localPixelIdx]);
    if (any(pixel >= uTargetSize.xy))
    {
        return;
    }

    const float2 targetSize = float2(uTargetSize.xy);

    // Sky bin (specialized at pipeline creation): shade empty/sky pixels only.
    if (kSpecIsSky != 0u)
    {
        const float3 farPoint = reconstructWorldPosition(pixel, targetSize, 0.0f, uInvViewProj);
        const float3 viewDir = normalize(farPoint - uCameraPosition.xyz);
        const float2 skyUV = getIBLAtlasUV(octahedralEncode(viewDir), 0u, uCascadeShadow.params.w);
        const float3 sky = gSkyIBL.SampleLevel(gLinearClampSampler, skyUV, 0.0f).rgb;
        gSceneColor[pixel] = float4(sky, 1.0f);
        gAovBaseColor[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gAovWorldNormal[pixel] = float4(0.5f, 0.5f, 0.5f, 0.0f);
        gAovRoughnessMetallic[pixel] = float4(0.0f, 0.0f, 1.0f, 0.0f);
        gAovLinearDepth[pixel] = 0.0f;
        gAovMotionVectors[pixel] = float2(0.0f, 0.0f);
        gAovEmissive[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const uint visId = gVisibilityBuffer.Load(int3(pixel, 0));
    if (!isVisBufferValid(visId))
    {
        return;
    }

    const uint clusterSlot = unpackVisBufferClusterSlot(visId);
    const uint triId = unpackVisBufferTriangleId(visId);
    const VisibleCluster vc = gVisibleClusters[clusterSlot];
    const SceneInstanceData inst = gInstanceData[vc.instanceIndex];
    const GpuMaterial material = gMaterialTable[inst.materialIndex];

    const PackedTransform3x4 xform = gWorldFromLocal[vc.instanceIndex];
    const PackedTransform3x4 prevXform =
        loadInstancePrevTransform(gInstancePayload, inst.payloadHeader, xform, uShadeParams.z);
    VisBufferTriangle tri;
    if (kSpecHasPagedGeometry != 0u && ((vc.flags & GP_VISIBLE_CLUSTER_FLAG_PAGED) != 0u))
    {
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        const PageResidencyEntry res = gPageResidencyTable[fixup.pageIndex];
        tri = fetchPagedVisBufferTriangle(gGeometryPagePool, fixup, res, xform, uViewProj, triId);
    }
    else
    {
        tri = fetchVisBufferTriangleBda(
            uGeometryPool,
            inst,
            xform,
            uViewProj,
            vc.meshletIndex,
            triId,
            loadInstanceSkinningOffset(gInstancePayload, inst.payloadHeader)
        );
    }
    const VisBufferSurface surf = resolveVisBufferSurface(tri, pixel, targetSize);

    const float4 baseColorSample = sampleBindlessGrad(material.textures0.x, surf.uv, surf.uvDdx, surf.uvDdy);
    const float3 albedo = decodeSRGB(baseColorSample.rgb) * material.baseColorFactor.rgb;

    const float4 metallicRoughness = sampleBindlessGrad(material.textures0.y, surf.uv, surf.uvDdx, surf.uvDdy);
    const float metallic = saturate(metallicRoughness.b * material.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * material.materialParams.y);

    const float rawAO = sampleBindlessGrad(material.textures0.w, surf.uv, surf.uvDdx, surf.uvDdy).r;
    const float bakedAO = lerp(1.0f, rawAO, saturate(material.emissiveOcclusion.w));

    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    if (kSpecHasEmissive != 0u || kSpecHasExtendedPbr != 0u || kSpecFallbackMaterial != 0u)
    {
        const float3 emissiveSample =
            decodeSRGB(sampleBindlessGrad(material.textures1.x, surf.uv, surf.uvDdx, surf.uvDdy).rgb);
        emissive = emissiveSample * material.emissiveOcclusion.xyz;
    }

    const float3 geomN = surf.worldNormal;
    float3 N = geomN;
    const float3 rawT = surf.worldTangent.xyz - geomN * dot(surf.worldTangent.xyz, geomN);
    const float tangentLength = length(rawT);
    if (tangentLength > 0.0001f)
    {
        const float3 T = rawT / tangentLength;
        const float tangentSign = (surf.worldTangent.w < 0.0f) ? -1.0f : 1.0f;
        const float3 B = cross(geomN, T) * tangentSign;

        float3 tsNormal;
        tsNormal.xy = sampleBindlessGrad(material.textures0.z, surf.uv, surf.uvDdx, surf.uvDdy).xy * (255.0f / 127.0f) -
                      (128.0f / 127.0f);
        tsNormal.z = sqrt(saturate(1.0f - dot(tsNormal.xy, tsNormal.xy)));
        tsNormal.xy *= material.materialParams.w;
        const float tsLen = length(tsNormal);
        if (tsLen > 0.0001f)
        {
            tsNormal /= tsLen;
            N = normalize(T * tsNormal.x + B * tsNormal.y + geomN * tsNormal.z);
        }
    }

    const float ssao = gSSAO.Load(int3(pixel, 0)).w;
    const float ao = ssao * bakedAO;

    const float3 worldPos = surf.worldPosition;
    const float3 toEye = uCameraPosition.xyz - worldPos;
    const float cameraDist = length(toEye);
    const float3 V = toEye / max(cameraDist, 0.0001f);

    float3 color = float3(0.0f, 0.0f, 0.0f);
    for (uint lightIndex = 0u; lightIndex < uLightGrid.lights.x; ++lightIndex)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[lightIndex], worldPos);
        float shadow = 1.0f;
        if (lightIndex == 0u)
        {
            if (uTargetSize.z != 0u)
            {
                const float vsmShadow = gVsmShadowMask.Load(int3(pixel, 0));
                shadow = (vsmShadow >= 0.0f)
                             ? vsmShadow
                             : evaluateCascadedShadow(
                                   gShadowCascade0,
                                   gShadowCascade1,
                                   gShadowCascade2,
                                   gShadowCascade3,
                                   uCascadeShadow,
                                   worldPos,
                                   N,
                                   cameraDist
                               );
            }
            else
            {
                shadow = evaluateCascadedShadow(
                    gShadowCascade0,
                    gShadowCascade1,
                    gShadowCascade2,
                    gShadowCascade3,
                    uCascadeShadow,
                    worldPos,
                    N,
                    cameraDist
                );
            }
        }
        color += evaluateBRDF(N, V, lightSample.L, albedo, metallic, roughness, lightSample.irradiance * shadow);
    }

    const uint2 cellRange = gLightGridCells[computeLightGridCellIndexAtPixel(uLightGrid, pixel, worldPos)];
    for (uint slot = 0u; slot < cellRange.y; ++slot)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[gLightGridIndices[cellRange.x + slot]], worldPos);
        if (any(lightSample.irradiance > 0.0f))
        {
            color += evaluateBRDF(N, V, lightSample.L, albedo, metallic, roughness, lightSample.irradiance);
        }
    }

    const float NoV = max(dot(N, V), 0.0001f);
    const float3 R = reflect(-V, N);
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
    const float3 envBRDF = envBRDFApprox(f0, roughness, NoV);
    const float3 kD = (1.0f - envBRDF) * (1.0f - metallic);

    const float2 diffUV = getIBLAtlasUV(octahedralEncode(N), 3u, uCascadeShadow.params.w);
    const float3 diffuseIrradiance = gSkyIBL.SampleLevel(gLinearClampSampler, diffUV, 0.0f).rgb;
    const float3 specularRadiance = samplePrefilteredIBL(gSkyIBL, gLinearClampSampler, uCascadeShadow.params.w, R, roughness);
    const float specAO = computeSpecularAO(NoV, ao, roughness);

    const float3 ambient = (kD * albedo * diffuseIrradiance * ao + envBRDF * specularRadiance * specAO) * uCameraPosition.w;
    color += ambient + emissive;

    const float3 prevWorldPos = transformPoint(prevXform, surf.prevLocalPosition);
    const float4 currClip = mul(uCurrUnjitteredViewProj, float4(worldPos, 1.0f));
    const float4 prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPos, 1.0f));
    const float2 currNDC = currClip.xy / max(abs(currClip.w), 0.00001f);
    const float2 prevNDC = prevClip.xy / max(abs(prevClip.w), 0.00001f);
    const float2 motionVector = ndcToUV(currNDC) - ndcToUV(prevNDC);

    gSceneColor[pixel] = float4(color, 1.0f);
    gAovBaseColor[pixel] = float4(sqrt(max(albedo, 0.0f)), 1.0f);
    gAovWorldNormal[pixel] = float4(N * 0.5f + 0.5f, 1.0f);
    gAovRoughnessMetallic[pixel] = float4(metallic, roughness, bakedAO, 1.0f);
    gAovLinearDepth[pixel] = cameraDist;
    gAovMotionVectors[pixel] = motionVector;
    gAovEmissive[pixel] = float4(emissive, 1.0f);
}
