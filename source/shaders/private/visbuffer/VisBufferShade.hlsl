// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer tile/material-binned indirect compute shading pass (RND-903):
// Dispatched indirectly once per active `VisShadingModel` bin (`Sky`, `StandardPbr`, `EmissivePbr`, `ExtendedPbr`)
// from `gTileIndirectArgs` / `gTileWorklists` produced by `VisBufferTileClassify.hlsl`.
// Reconstructs surface attributes + analytic partial derivatives via `VisBufferResolve.hlsli` (64-bit BDA), samples
// textures from the global `BindlessTable` (set 5) via `SampleGrad()`, and writes lit HDR radiance directly to
// `SceneColorHDR`, matching the legacy `GBuffer` + `DeferredLighting` PBR pipeline while eliminating the 4-MRT GBuffer.

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/material/MaterialLayers.hlsli"
#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"
#include "/Engine/Shaders/private/materials/ShadingNormal.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"

float4x4 uViewProj;
float4x4 uInvViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;
CascadeShadowParams uCascadeShadow;   // `params.w`: SkyIBL quadrant texels.
float4 uCameraPosition;     // xyz: eye, w: ambient intensity.
uint4 uTargetSize;          // xy: target width and height in pixels, z: bit 0 VSM shadow mask on, bit 1 GI replaces the sky.
uint4 uShadeParams;         // x: active VisShadingModel bin, y: maxTilesPerBin, z: GPU Scene frame,
                            // w: asfloat pre-exposure.
GeometryPoolBda uGeometryPool;
LightGridParams uLightGrid;

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(3)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(4)]] StructuredBuffer<float4> gInstancePayload;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(7)]] StructuredBuffer<uint> gTileWorklists;
[[vk::binding(8)]] StructuredBuffer<uint2> gLightGridCells;
[[vk::binding(9)]] Texture2D<float> gShadowCascade0;
[[vk::binding(10)]] Texture2D<float> gShadowCascade1;
[[vk::binding(11)]] Texture2D<float> gShadowCascade2;
[[vk::binding(12)]] Texture2D<float> gShadowCascade3;
[[vk::binding(13)]] Texture2D<float4> gSSAO;
[[vk::binding(14)]] Texture2D<float4> gSkyIBL;
[[vk::binding(15)]] SamplerState gMaterialSampler;
[[vk::binding(16)]] SamplerState gLinearClampSampler;
[[vk::binding(17)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSceneColor;
[[vk::binding(18)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gAovBaseColor;
[[vk::binding(19)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gAovWorldNormal;
[[vk::binding(20)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gAovRoughnessMetallic;
[[vk::binding(21)]] [[vk::image_format("r32f")]] RWTexture2D<float> gAovLinearDepth;
[[vk::binding(22)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> gAovMotionVectors;
[[vk::binding(23)]] ByteAddressBuffer gGeometryPagePool;
[[vk::binding(24)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(25)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;
[[vk::binding(26)]] StructuredBuffer<uint> gLightGridIndices;
[[vk::binding(27)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(28)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gAovEmissive;   // Read by the path tracer.
[[vk::binding(29)]] Texture2D<float> gVsmShadowMask;
[[vk::binding(30)]] Texture2DArray<float2> gEnergyLut;   // Layered BSDF energy tables.
[[vk::binding(31)]] [[vk::image_format("rg32ui")]] RWTexture2D<uint2> gAovMaterial;   // `MaterialClosures.hlsli`.
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

float4 sampleBindlessGrad(uint slot, float2 uv, float2 ddxUv, float2 ddyUv)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].SampleGrad(gMaterialSampler, uv, ddxUv, ddyUv);
}

[numthreads(GP_VIS_SHADE_TILE_SIZE, GP_VIS_SHADE_TILE_SIZE, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    const uint activeBin = uShadeParams.x;
    const uint maxTilesPerBin = uShadeParams.y;
    const uint packedTile = gTileWorklists[activeBin * maxTilesPerBin + groupId.x];
    const uint2 tileCoord = unpackVisTileCoord(packedTile);
    const uint2 pixel = tileCoord * GP_VIS_SHADE_TILE_SIZE + gtid.xy;

    if (any(pixel >= uTargetSize.xy))
    {
        return;
    }

    const float2 targetSize = float2(uTargetSize.xy);
    const uint visId = gVisibilityBuffer.Load(int3(pixel, 0));

    // Sky bin: shade only empty/sky pixels.
    if (activeBin == GP_VIS_SHADING_MODEL_SKY)
    {
        if (isVisBufferValid(visId))
        {
            return;
        }
        const float3 farPoint = reconstructWorldPosition(pixel, targetSize, 0.0f, uInvViewProj);
        const float3 viewDir = normalize(farPoint - uCameraPosition.xyz);
        const float2 skyUV = getIBLAtlasUV(octahedralEncode(viewDir), 0u, uCascadeShadow.params.w);
        const float3 sky = gSkyIBL.SampleLevel(gLinearClampSampler, skyUV, 0.0f).rgb;
        gSceneColor[pixel] = float4(applyPreExposure(sky, asfloat(uShadeParams.w)), 1.0f);
        gAovBaseColor[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gAovWorldNormal[pixel] = float4(0.5f, 0.5f, 0.5f, 0.0f);
        gAovRoughnessMetallic[pixel] = float4(0.0f, 0.0f, 1.0f, 0.0f);
        gAovLinearDepth[pixel] = 0.0f;
        gAovMotionVectors[pixel] = float2(0.0f, 0.0f);
        gAovMaterial[pixel] = uint2(0u, 0u);
        return;
    }

    if (!isVisBufferValid(visId))
    {
        return;
    }

    const uint clusterSlot = unpackVisBufferClusterSlot(visId);
    const uint triId = unpackVisBufferTriangleId(visId);
    const VisibleCluster vc = gVisibleClusters[clusterSlot];
    const SceneInstanceData inst = gInstanceData[vc.instanceIndex];
    const GpuMaterial material = gMaterialTable[inst.materialIndex];
    const uint pixelBin = classifyVisMaterialModel(material.textures2AndFlags.y);
    if (pixelBin != activeBin)
    {
        return;
    }

    // Reconstruct triangle attributes & analytic UV partial derivatives directly from `GeometryPagePool` (paged
    // clusters) or via 64-bit BDA from `GeometryPool` (`VisBufferResolve.hlsli`).
    const PackedTransform3x4 xform = gWorldFromLocal[vc.instanceIndex];
    const PackedTransform3x4 prevXform =
        loadInstancePrevTransform(gInstancePayload, inst.payloadHeader, xform, uShadeParams.z);
    VisBufferTriangle tri;
    if ((vc.flags & GP_VISIBLE_CLUSTER_FLAG_PAGED) != 0u)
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

    // Sample material maps from the bindless heap using analytic `SampleGrad`.
    const float4 baseColorSample = sampleBindlessGrad(material.textures0.x, surf.uv, surf.uvDdx, surf.uvDdy);
    const float3 albedo = baseColorSample.rgb * material.baseColorFactor.rgb;

    const float4 metallicRoughness = sampleBindlessGrad(material.textures0.y, surf.uv, surf.uvDdx, surf.uvDdy);
    const float metallic = saturate(metallicRoughness.b * material.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * material.materialParams.y);

    const float rawAO = sampleBindlessGrad(material.textures0.w, surf.uv, surf.uvDdx, surf.uvDdy).r;
    const float bakedAO = lerp(1.0f, rawAO, saturate(material.emissiveOcclusion.w));

    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    if (activeBin == GP_VIS_SHADING_MODEL_EMISSIVE || activeBin == GP_VIS_SHADING_MODEL_EXTENDED)
    {
        const float3 emissiveSample =
            sampleBindlessGrad(material.textures1.x, surf.uv, surf.uvDdx, surf.uvDdy).rgb;
        emissive = emissiveSample * material.emissiveOcclusion.xyz;
    }

    // Tangent-space normal mapping with Gram-Schmidt TBN orthogonalization (matches `GBuffer.hlsl`).
    const float3 geomN = surf.worldNormal;
    float3 N = geomN;
    const float3 rawT = surf.worldTangent.xyz - geomN * dot(surf.worldTangent.xyz, geomN);
    const float tangentLength = length(rawT);
    float3 shadingTangent = float3(0.0f, 0.0f, 0.0f);   // Zero: `prepareMaterialLayers` builds one from `N`.
    if (tangentLength > 0.0001f)
    {
        const float3 T = rawT / tangentLength;
        const float tangentSign = (surf.worldTangent.w < 0.0f) ? -1.0f : 1.0f;
        const float3 B = cross(geomN, T) * tangentSign;
        shadingTangent = getMaterialAnisotropyTangent(material, T, B);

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
    const float3 facePlane = cross(tri.worldPos[1] - tri.worldPos[0], tri.worldPos[2] - tri.worldPos[0]);
    const float side = getFacingSide(facePlane, geomN, V);
    N = turnNormalToViewer(N, side, V);
    const bool isDoubleSided = (material.textures2AndFlags.y & GP_MATERIAL_FLAG_DOUBLE_SIDED) != 0u;

    // Only the `ExtendedPbr` tile bin holds layered closures; the other bins never read the closure cache line.
    MaterialSlab slab = makeMaterialSlab(albedo, metallic, roughness);
    if (activeBin == GP_VIS_SHADING_MODEL_EXTENDED)
    {
        slab = makeMaterialSlabFromTable(material, albedo, metallic, roughness);
    }
    const MaterialLayersContext layers =
        prepareMaterialLayers(slab, N, V, shadingTangent, gEnergyLut, gLinearClampSampler);

    // Directional lights light every pixel; the first one is the sun and the only one with shadow maps.
    float3 color = float3(0.0f, 0.0f, 0.0f);
    for (uint lightIndex = 0u; lightIndex < uLightGrid.lights.x; ++lightIndex)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[lightIndex], worldPos);
        float shadow = 1.0f;
        if (lightIndex == 0u)
        {
            if ((uTargetSize.z & 1u) != 0u)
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
        color += evaluateMaterialLayers(layers, V, lightSample.L, gEnergyLut, gLinearClampSampler) * lightSample.irradiance *
                 (shadow * getSheetVisibility(isDoubleSided, geomN * side, lightSample.L));
    }

    // Point and spot lights listed by the froxel holding this pixel.
    const uint2 cellRange = gLightGridCells[computeLightGridCellIndexAtPixel(uLightGrid, pixel, worldPos)];
    for (uint slot = 0u; slot < cellRange.y; ++slot)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[gLightGridIndices[cellRange.x + slot]], worldPos);
        if (any(lightSample.irradiance > 0.0f))
        {
            color += evaluateMaterialLayers(layers, V, lightSample.L, gEnergyLut, gLinearClampSampler) * lightSample.irradiance *
                     getSheetVisibility(isDoubleSided, geomN * side, lightSample.L);
        }
    }

    // Image-based lighting (diffuse irradiance + split-sum prefiltered specular) modulated by SSAO.
    const float NoV = layers.NoV;
    const float3 R = reflect(-V, N);
    const MaterialEnvironmentResponse environment = evaluateMaterialEnvironment(layers);

    const float2 diffUV = getIBLAtlasUV(octahedralEncode(N), 3u, uCascadeShadow.params.w);
    const float3 diffuseIrradiance = gSkyIBL.SampleLevel(gLinearClampSampler, diffUV, 0.0f).rgb;
    const float3 specularRadiance = samplePrefilteredIBL(
        gSkyIBL, gLinearClampSampler, uCascadeShadow.params.w, R, environment.specularRoughness
    );
    float3 coatRadiance = float3(0.0f, 0.0f, 0.0f);
    if (environment.coat > 0.0f)
    {
        coatRadiance = environment.coat *
                       samplePrefilteredIBL(gSkyIBL, gLinearClampSampler, uCascadeShadow.params.w, R, environment.coatRoughness);
    }
    const float specAO = computeSpecularAO(NoV, ao, roughness);

    // Global illumination brings the light of every lobe itself. Adding the sky here to subtract it there would leave
    // the rounding error of a noon sky in every dark room.
    const float skyWeight = ((uTargetSize.z & 2u) != 0u) ? 0.0f : 1.0f;
    const float3 ambient =
        (environment.diffuse * diffuseIrradiance * ao +
         (environment.specular * specularRadiance + coatRadiance) * specAO) *
        (skyWeight * uCameraPosition.w);
    color += ambient + emissive;

    // Analytic screen-space motion vectors (matches `Velocity.hlsl:mainPS` unjittered UV delta).
    const float3 prevWorldPos = transformPoint(prevXform, surf.prevLocalPosition);
    const float4 currClip = mul(uCurrUnjitteredViewProj, float4(worldPos, 1.0f));
    const float4 prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPos, 1.0f));
    const float2 currNDC = currClip.xy / max(abs(currClip.w), 0.00001f);
    const float2 prevNDC = prevClip.xy / max(abs(prevClip.w), 0.00001f);
    const float2 motionVector = ndcToUV(currNDC) - ndcToUV(prevNDC);

    // Emit lit HDR radiance + 5 demodulated AOVs (`baseColor`, `worldNormal`, `roughnessMetallic`, `linearDepth`,
    // `motionVectors`) for TAA, post-FX, debug views, and Phase 14 path-tracing denoising (RND-904).
    gSceneColor[pixel] = float4(applyPreExposure(color, asfloat(uShadeParams.w)), 1.0f);
    gAovBaseColor[pixel] = float4(sqrt(max(albedo, 0.0f)), 1.0f);
    gAovWorldNormal[pixel] = float4(N * 0.5f + 0.5f, 1.0f);
    gAovRoughnessMetallic[pixel] = float4(metallic, roughness, bakedAO, 1.0f);
    gAovLinearDepth[pixel] = cameraDist;
    gAovMotionVectors[pixel] = motionVector;
    gAovEmissive[pixel] = float4(min(emissive, kMaxHalfFloat), 1.0f);
    gAovMaterial[pixel] = packMaterialAov(inst.materialIndex, layers.T);
}
