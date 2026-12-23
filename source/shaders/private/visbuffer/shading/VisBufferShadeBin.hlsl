// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Per-material pixel-binned Visibility Buffer compute shading pass (P3.6):
// Dispatched indirectly once per active material bin (bin 0 = sky, bin `1 + materialIndex` = material) using the
// compacted pixel list (`gShadingBinMeta` + `gShadingBinPixels`) produced by `ShadingBinBuild.hlsl`.
// Feature toggles are specialized via Vulkan `[[vk::constant_id(0..5)]]` (`ShadingBinFeatureDomain`), eliminating
// sky/emissive/paged/closure-tier branches per material permutation while keeping a single compiled SPIR-V module.
//
// Compiled materials (P8.1): the host builds this file again per material shader with `GP_COMPILED_MATERIAL=1` and
// `GP_COMPILED_MATERIAL_HEADER` naming the header `materialc` generated. That build replaces the fixed-function
// material fetch below with `evaluateMaterialPixel`, fed with analytic derivatives seeded from the VisBuffer
// barycentrics; lighting, AOVs and motion vectors stay shared, so both paths shade identically.
#if !defined(GP_COMPILED_MATERIAL)
    #define GP_COMPILED_MATERIAL 0
#endif

#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/material/MaterialLayers.hlsli"
#include "/Engine/RenderCore/lighting/SkyLighting.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"
#include "/Engine/Shaders/private/materials/ShadingNormal.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"
#include "/Engine/Shaders/private/visbuffer/shading/ShadingBinCommon.hlsli"

// Pipeline specialization constants (`ShadingBinFeatureDomain` in `ShadingBins.hpp`).
// Defaults keep an unspecialized reflection compile with all bindings alive.
[[vk::constant_id(0)]] const uint kSpecIsSky = 0u;
[[vk::constant_id(1)]] const uint kSpecHasEmissive = 1u;
[[vk::constant_id(2)]] const uint kSpecHasExtendedPbr = 1u;
[[vk::constant_id(3)]] const uint kSpecHasPagedGeometry = 1u;
[[vk::constant_id(4)]] const uint kSpecFallbackMaterial = 0u;
[[vk::constant_id(5)]] const uint kSpecClosureTier = 1u;   // 0: 1-slab fast bin, 1: layered closures.

float4x4 uViewProj;
float4x4 uInvViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;
CascadeShadowParams uCascadeShadow;   // `params.w`: SkyIBL quadrant texels.
float4 uCameraPosition;               // xyz: eye, w: ambient intensity.
uint4 uTargetSize;                    // xy: target width and height in pixels, z: bit 0 VSM shadow mask on, bit 1 GI replaces the sky,
                                      // w: asfloat previous frame's material time (WPO motion vectors).
uint4 uShadeParams;                   // x: active shading bin index, y: asfloat time (s), z: GPU Scene frame,
                                      // w: asfloat material texture mip bias (log2; the upscaler's hook, P10.1).
GeometryPoolBda uGeometryPool;
LightGridParams uLightGrid;
float4 uExposure;                     // x: pre-exposure of the scene color, yzw: unused.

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
[[vk::binding(32)]] Texture2DArray<float2> gEnergyLut;   // Layered BSDF energy tables.
[[vk::binding(33)]] [[vk::image_format("rg32ui")]] RWTexture2D<uint2> gAovMaterial;   // `MaterialClosures.hlsli`.
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

#if GP_COMPILED_MATERIAL
// The parameter collection, then one block per compiled material (`GpuMaterial.reserved.x` is its offset).
[[vk::binding(31)]] ByteAddressBuffer gMaterialParameters;
    #include GP_COMPILED_MATERIAL_HEADER

/// Evaluates the material's vertex stage at the three corners, as `VisBufferRaster.hlsl` did, and moves them by the
/// world position offset so the resolve meets the rasterized triangle. Returns last frame's corners, displaced with
/// last frame's transform and time, for the motion vectors.
void evaluateMaterialCorners(
    inout VisBufferTriangle tri,
    uint parameterOffset,
    float time,
    float previousTime,
    PackedTransform3x4 prevXform,
    out MaterialVertexOutputs corners[3],
    out float3 prevWorldPos[3]
)
{
    [unroll] for (uint i = 0u; i < 3u; ++i)
    {
        MaterialVertexParameters vertexParameters;
        vertexParameters.worldPosition = tri.worldPos[i];
        vertexParameters.texCoord = tri.uv0[i];
        vertexParameters.vertexColor = float4(1.0f, 1.0f, 1.0f, 1.0f);
        vertexParameters.time = time;
        vertexParameters.parameterOffset = parameterOffset;
        corners[i] = getDefaultMaterialVertexOutputs();
        evaluateMaterialVertex(vertexParameters, corners[i]);
        prevWorldPos[i] = transformPoint(prevXform, tri.prevLocalPos[i]);
    #if GP_MATERIAL_WPO
        MaterialVertexOutputs previous = getDefaultMaterialVertexOutputs();
        evaluateMaterialVertex(
            makePreviousMaterialVertexParameters(vertexParameters, prevWorldPos[i], previousTime), previous
        );
        prevWorldPos[i] += previous.worldPositionOffset;
        tri.worldPos[i] += corners[i].worldPositionOffset;
        tri.clipPos[i] = mul(uViewProj, float4(tri.worldPos[i], 1.0f));
    #endif
    }
}

/// Blends the corners' custom interpolators with the pixel's barycentrics and their derivatives, so the pixel stage
/// reads them as exact dual numbers.
void interpolateMaterialVertexOutputs(
    MaterialVertexOutputs corners[3], VisBufferBarycentrics bary, inout MaterialPixelParameters parameters
)
{
    [unroll] for (uint k = 0u; k < GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE; ++k)
    {
        parameters.interpolators[k] = dualConstant(float4(0.0f, 0.0f, 0.0f, 0.0f));
    }
    #if GP_MATERIAL_INTERPOLATOR_COUNT > 0
    [unroll] for (uint j = 0u; j < GP_MATERIAL_INTERPOLATOR_COUNT; ++j)
    {
        const float4 a = corners[0].interpolators[j];
        const float4 b = corners[1].interpolators[j];
        const float4 c = corners[2].interpolators[j];
        parameters.interpolators[j] = makeDual(
            bary.lambda.x * a + bary.lambda.y * b + bary.lambda.z * c,
            bary.ddx.x * a + bary.ddx.y * b + bary.ddx.z * c,
            bary.ddy.x * a + bary.ddy.y * b + bary.ddy.z * c
        );
    }
    #endif
}
#endif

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
        gSceneColor[pixel] = float4(applyPreExposure(sky, uExposure.x), 1.0f);
        gAovBaseColor[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gAovWorldNormal[pixel] = float4(0.5f, 0.5f, 0.5f, 0.0f);
        gAovRoughnessMetallic[pixel] = float4(0.0f, 0.0f, 1.0f, 0.0f);
        gAovLinearDepth[pixel] = 0.0f;
        gAovMotionVectors[pixel] = float2(0.0f, 0.0f);
        gAovEmissive[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gAovMaterial[pixel] = uint2(0u, 0u);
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
    // The bin key: the meshlet-resolved material (`inst.materialIndex` is only the instance base).
    const GpuMaterial material = gMaterialTable[vc.materialIndex];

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
#if GP_COMPILED_MATERIAL
    // shortcut: WPO leaves the normals and tangents undisplaced, and shadows / VSM / HZB / ray tracing still see the
    // undisplaced mesh; fine for sway-sized offsets, revisit with the first material that moves vertices far.
    MaterialVertexOutputs materialCorners[3];
    float3 prevWorldCorners[3];
    evaluateMaterialCorners(
        tri, material.reserved.x, asfloat(uShadeParams.y), asfloat(uTargetSize.w), prevXform, materialCorners,
        prevWorldCorners
    );
#endif
    const VisBufferSurface surf = resolveVisBufferSurface(tri, pixel, targetSize);

#if GP_COMPILED_MATERIAL
    const VisBufferBarycentrics bary = computeVisBufferPixelBarycentrics(tri, pixel, targetSize);
    MaterialPixelParameters materialParameters;
    materialParameters.texCoord = makeDual(surf.uv, surf.uvDdx, surf.uvDdy);
    materialParameters.worldPosition = makeDual(
        surf.worldPosition,
        visInterpolateDdx(bary, tri.worldPos[0], tri.worldPos[1], tri.worldPos[2]),
        visInterpolateDdy(bary, tri.worldPos[0], tri.worldPos[1], tri.worldPos[2])
    );
    materialParameters.vertexColor = dualConstant(float4(1.0f, 1.0f, 1.0f, 1.0f));   // VisBuffer has no color yet.
    materialParameters.time = asfloat(uShadeParams.y);
    materialParameters.parameterOffset = material.reserved.x;
    materialParameters.textureMipBias = asfloat(uShadeParams.w);
    interpolateMaterialVertexOutputs(materialCorners, bary, materialParameters);
    MaterialPixelOutputs materialOutputs = getDefaultMaterialPixelOutputs();
    evaluateMaterialPixel(materialParameters, materialOutputs);

    const float3 albedo = materialOutputs.baseColor;
    const float metallic = saturate(materialOutputs.metallic);
    const float roughness = saturate(materialOutputs.roughness);
    const float bakedAO = materialOutputs.ambientOcclusion;
    const float3 emissive = materialOutputs.emissive;
#else
    const float4 baseColorSample = sampleBindlessGrad(material.textures0.x, surf.uv, surf.uvDdx, surf.uvDdy);
    const float3 albedo = baseColorSample.rgb * material.baseColorFactor.rgb;

    const float4 metallicRoughness = sampleBindlessGrad(material.textures0.y, surf.uv, surf.uvDdx, surf.uvDdy);
    const float metallic = saturate(metallicRoughness.b * material.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * material.materialParams.y);

    const float rawAO = sampleBindlessGrad(material.textures0.w, surf.uv, surf.uvDdx, surf.uvDdy).r;
    const float bakedAO = lerp(1.0f, rawAO, saturate(material.emissiveOcclusion.w));

    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    if (kSpecHasEmissive != 0u || kSpecHasExtendedPbr != 0u || kSpecFallbackMaterial != 0u)
    {
        const float3 emissiveSample =
            sampleBindlessGrad(material.textures1.x, surf.uv, surf.uvDdx, surf.uvDdy).rgb;
        emissive = emissiveSample * material.emissiveOcclusion.xyz;
    }
#endif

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

#if GP_COMPILED_MATERIAL
        float3 tsNormal = materialOutputs.normal;
#else
        float3 tsNormal;
        tsNormal.xy = sampleBindlessGrad(material.textures0.z, surf.uv, surf.uvDdx, surf.uvDdy).xy * (255.0f / 127.0f) -
                      (128.0f / 127.0f);
        tsNormal.z = sqrt(saturate(1.0f - dot(tsNormal.xy, tsNormal.xy)));
        tsNormal.xy *= material.materialParams.w;
#endif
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

    // The 1-slab fast bin never reads the closure cache line.
    MaterialSlab slab = makeMaterialSlab(albedo, metallic, roughness);
    if (kSpecClosureTier != 0u)
    {
        slab = makeMaterialSlabFromTable(material, albedo, metallic, roughness);
    }
    const MaterialLayersContext layers =
        prepareMaterialLayers(slab, N, V, shadingTangent, gEnergyLut, gLinearClampSampler);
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
#if GP_COMPILED_MATERIAL && GP_MATERIAL_SHADING_MODEL == GP_MATERIAL_SHADING_MODEL_UNLIT
    color = emissive;   // Unlit: the emissive output is the color; the compiler drops the lighting above.
#endif

#if GP_COMPILED_MATERIAL
    const float3 prevWorldPos = bary.lambda.x * prevWorldCorners[0] + bary.lambda.y * prevWorldCorners[1] +
                                bary.lambda.z * prevWorldCorners[2];
#else
    const float3 prevWorldPos = transformPoint(prevXform, surf.prevLocalPosition);
#endif
    const float4 currClip = mul(uCurrUnjitteredViewProj, float4(worldPos, 1.0f));
    const float4 prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPos, 1.0f));
    const float2 currNDC = currClip.xy / max(abs(currClip.w), 0.00001f);
    const float2 prevNDC = prevClip.xy / max(abs(prevClip.w), 0.00001f);
    const float2 motionVector = ndcToUV(currNDC) - ndcToUV(prevNDC);

    gSceneColor[pixel] = float4(applyPreExposure(color, uExposure.x), 1.0f);
    gAovBaseColor[pixel] = float4(sqrt(max(albedo, 0.0f)), 1.0f);
    gAovWorldNormal[pixel] = float4(N * 0.5f + 0.5f, 1.0f);
    gAovRoughnessMetallic[pixel] = float4(metallic, roughness, bakedAO, 1.0f);
    gAovLinearDepth[pixel] = cameraDist;
    gAovMotionVectors[pixel] = motionVector;
    gAovEmissive[pixel] = float4(min(emissive, kMaxHalfFloat), 1.0f);
    gAovMaterial[pixel] = packMaterialAov(vc.materialIndex, layers.T);
}
