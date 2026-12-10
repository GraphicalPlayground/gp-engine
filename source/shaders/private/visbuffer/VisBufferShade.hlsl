// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Visibility Buffer tile/material-binned indirect compute shading pass (RND-903):
// Dispatched indirectly once per active `VisShadingModel` bin (`Sky`, `StandardPbr`, `EmissivePbr`, `ExtendedPbr`)
// from `gTileIndirectArgs` / `gTileWorklists` produced by `VisBufferTileClassify.hlsl`.
// Reconstructs surface attributes + analytic partial derivatives via `VisBufferResolve.hlsli` (64-bit BDA), samples
// textures from the global `BindlessTable` (set 5) via `SampleGrad()`, and writes lit HDR radiance directly to
// `SceneColorHDR`, matching the legacy `GBuffer` + `DeferredLighting` PBR pipeline while eliminating the 4-MRT GBuffer.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisBufferResolve.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4x4 uViewProj;
float4x4 uInvViewProj;
float4x4 uCurrUnjitteredViewProj;
float4x4 uPrevUnjitteredViewProj;
float4x4 uCascadeViewProj[GP_SHADOW_CASCADE_COUNT];
float4 uCascadeSplits;      // x, y, z, w: world-space far distance of cascades 0..3 from the camera.
float4 uShadowParams;       // x: shadow map texel size (1 / size), y: normal bias, z: depth bias, w: IBL quadrant texels.
float4 uCameraPosition;     // xyz: eye, w: ambient intensity.
float4 uSunDirection;       // xyz: direction toward the sun (normalized), w: illuminance.
uint4 uGrid;                // x: light count, y: light tiles along X, z: target width, w: target height.
uint4 uShadeParams;         // x: active VisShadingModel bin, y: maxTilesPerBin, zw: unused.
GeometryPoolBda uGeometryPool;
float4 uLightPosRadius[GP_MAX_SCENE_LIGHTS];
float4 uLightColorIntensity[GP_MAX_SCENE_LIGHTS];

[[vk::binding(1)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(2)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(3)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(4)]] StructuredBuffer<PackedTransform3x4> gPrevWorldFromLocal;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(7)]] StructuredBuffer<uint> gTileWorklists;
[[vk::binding(8)]] StructuredBuffer<uint> gLightGrid;
[[vk::binding(9)]] Texture2D<float> gShadowCascade0;
[[vk::binding(10)]] Texture2D<float> gShadowCascade1;
[[vk::binding(11)]] Texture2D<float> gShadowCascade2;
[[vk::binding(12)]] Texture2D<float> gShadowCascade3;
[[vk::binding(13)]] Texture2D<float> gSSAO;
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
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

float4 sampleBindlessGrad(uint slot, float2 uv, float2 ddxUv, float2 ddyUv)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].SampleGrad(gMaterialSampler, uv, ddxUv, ddyUv);
}

float distributionGGX(float NoH, float alpha)
{
    const float alphaSquared = alpha * alpha;
    const float denominator = NoH * NoH * (alphaSquared - 1.0f) + 1.0f;
    return alphaSquared / (kPi * denominator * denominator);
}

float visibilitySmithGGXCorrelated(float NoV, float NoL, float alpha)
{
    const float alphaSquared = alpha * alpha;
    const float lambdaV = NoL * sqrt(NoV * NoV * (1.0f - alphaSquared) + alphaSquared);
    const float lambdaL = NoV * sqrt(NoL * NoL * (1.0f - alphaSquared) + alphaSquared);
    return 0.5f / max(lambdaV + lambdaL, 0.0001f);
}

float3 fresnelSchlick(float VoH, float3 f0)
{
    return f0 + (1.0f - f0) * pow(1.0f - VoH, 5.0f);
}

float3 envBRDFApprox(float3 f0, float roughness, float NoV)
{
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    const float4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28f * NoV)) * r.x + r.y;
    const float2 ab = float2(-1.04f, 1.04f) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

float computeSpecularAO(float NoV, float ao, float roughness)
{
    return saturate(pow(NoV + ao, exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);
}

float loadCascadeDepth(uint cascadeIndex, int2 coord)
{
    if (cascadeIndex == 0u)
    {
        return gShadowCascade0.Load(int3(coord, 0));
    }
    if (cascadeIndex == 1u)
    {
        return gShadowCascade1.Load(int3(coord, 0));
    }
    if (cascadeIndex == 2u)
    {
        return gShadowCascade2.Load(int3(coord, 0));
    }
    return gShadowCascade3.Load(int3(coord, 0));
}

float sampleShadowCascade(uint cascadeIndex, float3 worldPos, float3 N)
{
    const float normalBias = uShadowParams.y * (1.0f + float(cascadeIndex) * 0.75f);
    const float4 lightClip = mul(uCascadeViewProj[cascadeIndex], float4(worldPos + N * normalBias, 1.0f));
    if (lightClip.w <= 0.00001f)
    {
        return 1.0f;
    }

    const float3 ndc = lightClip.xyz / lightClip.w;
    const float2 uv = ndcToUV(ndc.xy);
    if (any(uv <= 0.001f) || any(uv >= 0.999f) || ndc.z <= 0.0f || ndc.z >= 1.0f)
    {
        return 1.0f;
    }

    const int mapSize = max(int(round(1.0f / max(uShadowParams.x, 0.0001f))), 1);
    const int2 centerTexel = clamp(int2(uv * float(mapSize)), int2(0, 0), int2(mapSize - 1, mapSize - 1));
    const float compareDepth = ndc.z + uShadowParams.z;

    float lit = 0.0f;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 tap = clamp(centerTexel + int2(dx, dy), int2(0, 0), int2(mapSize - 1, mapSize - 1));
            const float shadowDepth = loadCascadeDepth(cascadeIndex, tap);
            lit += (compareDepth >= shadowDepth) ? 1.0f : 0.0f;
        }
    }
    return lit * (1.0f / 9.0f);
}

float evaluateSunShadow(float3 worldPos, float3 N, float cameraDist)
{
    if (cameraDist >= uCascadeSplits.w || uShadowParams.x <= 0.0f)
    {
        return 1.0f;
    }

    uint cascadeIndex = 3u;
    if (cameraDist < uCascadeSplits.x)
    {
        cascadeIndex = 0u;
    }
    else if (cameraDist < uCascadeSplits.y)
    {
        cascadeIndex = 1u;
    }
    else if (cameraDist < uCascadeSplits.z)
    {
        cascadeIndex = 2u;
    }

    const float visibility = sampleShadowCascade(cascadeIndex, worldPos, N);
    const float fadeStart = uCascadeSplits.w * 0.88f;
    const float fade = saturate((cameraDist - fadeStart) / max(uCascadeSplits.w - fadeStart, 0.001f));
    return lerp(visibility, 1.0f, fade);
}

float3 samplePrefilteredIBL(float3 dir, float roughness)
{
    const float2 octUV = octahedralEncode(dir);
    const float quadTexels = uShadowParams.w;
    if (roughness <= 0.35f)
    {
        const float t = saturate(roughness / 0.35f);
        const float3 c0 = gSkyIBL.SampleLevel(gLinearClampSampler, getIBLAtlasUV(octUV, 0u, quadTexels), 0.0f).rgb;
        const float3 c1 = gSkyIBL.SampleLevel(gLinearClampSampler, getIBLAtlasUV(octUV, 1u, quadTexels), 0.0f).rgb;
        return lerp(c0, c1, t);
    }
    if (roughness <= 0.70f)
    {
        const float t = saturate((roughness - 0.35f) / 0.35f);
        const float3 c1 = gSkyIBL.SampleLevel(gLinearClampSampler, getIBLAtlasUV(octUV, 1u, quadTexels), 0.0f).rgb;
        const float3 c2 = gSkyIBL.SampleLevel(gLinearClampSampler, getIBLAtlasUV(octUV, 2u, quadTexels), 0.0f).rgb;
        return lerp(c1, c2, t);
    }
    const float t = saturate((roughness - 0.70f) / 0.30f);
    const float3 c2 = gSkyIBL.SampleLevel(gLinearClampSampler, getIBLAtlasUV(octUV, 2u, quadTexels), 0.0f).rgb;
    const float3 c3 = gSkyIBL.SampleLevel(gLinearClampSampler, getIBLAtlasUV(octUV, 3u, quadTexels), 0.0f).rgb;
    return lerp(c2, c3, t);
}

float3 evaluateBRDF(float3 N, float3 V, float3 L, float3 albedo, float metallic, float roughness, float3 lightColor)
{
    const float NoL = saturate(dot(N, L));
    if (NoL <= 0.0f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 H = normalize(V + L);
    const float NoV = max(dot(N, V), 0.0001f);
    const float NoH = saturate(dot(N, H));
    const float VoH = saturate(dot(V, H));

    const float alpha = max(roughness * roughness, 0.002f);
    const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    const float3 F = fresnelSchlick(VoH, f0);
    const float3 specular = distributionGGX(NoH, alpha) * visibilitySmithGGXCorrelated(NoV, NoL, alpha) * F;
    const float3 diffuse = (1.0f - F) * (1.0f - metallic) * albedo / kPi;
    return (diffuse + specular) * lightColor * NoL;
}

[numthreads(GP_VIS_SHADE_TILE_SIZE, GP_VIS_SHADE_TILE_SIZE, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    const uint activeBin = uShadeParams.x;
    const uint maxTilesPerBin = uShadeParams.y;
    const uint packedTile = gTileWorklists[activeBin * maxTilesPerBin + groupId.x];
    const uint2 tileCoord = unpackVisTileCoord(packedTile);
    const uint2 pixel = tileCoord * GP_VIS_SHADE_TILE_SIZE + gtid.xy;

    if (any(pixel >= uGrid.zw))
    {
        return;
    }

    const float2 targetSize = float2(uGrid.zw);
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
        const float2 skyUV = getIBLAtlasUV(octahedralEncode(viewDir), 0u, uShadowParams.w);
        const float3 sky = gSkyIBL.SampleLevel(gLinearClampSampler, skyUV, 0.0f).rgb;
        gSceneColor[pixel] = float4(sky, 1.0f);
        gAovBaseColor[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gAovWorldNormal[pixel] = float4(0.5f, 0.5f, 0.5f, 0.0f);
        gAovRoughnessMetallic[pixel] = float4(0.0f, 0.0f, 1.0f, 0.0f);
        gAovLinearDepth[pixel] = 0.0f;
        gAovMotionVectors[pixel] = float2(0.0f, 0.0f);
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
    const PackedTransform3x4 prevXform = gPrevWorldFromLocal[vc.instanceIndex];
    VisBufferTriangle tri;
    if ((vc.flags & GP_VISIBLE_CLUSTER_FLAG_PAGED) != 0u)
    {
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        const PageResidencyEntry res = gPageResidencyTable[fixup.pageIndex];
        tri = fetchPagedVisBufferTriangle(gGeometryPagePool, fixup, res, xform, uViewProj, triId);
    }
    else
    {
        tri = fetchVisBufferTriangleBda(uGeometryPool, inst, xform, uViewProj, vc.meshletIndex, triId);
    }
    const VisBufferSurface surf = resolveVisBufferSurface(tri, pixel, targetSize);

    // Sample material maps from the bindless heap using analytic `SampleGrad`.
    const float4 baseColorSample = sampleBindlessGrad(material.textures0.x, surf.uv, surf.uvDdx, surf.uvDdy);
    const float3 albedo = decodeSRGB(baseColorSample.rgb) * material.baseColorFactor.rgb;

    const float4 metallicRoughness = sampleBindlessGrad(material.textures0.y, surf.uv, surf.uvDdx, surf.uvDdy);
    const float metallic = saturate(metallicRoughness.b * material.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * material.materialParams.y);

    const float rawAO = sampleBindlessGrad(material.textures0.w, surf.uv, surf.uvDdx, surf.uvDdy).r;
    const float bakedAO = lerp(1.0f, rawAO, saturate(material.emissiveOcclusion.w));

    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    if (activeBin == GP_VIS_SHADING_MODEL_EMISSIVE || activeBin == GP_VIS_SHADING_MODEL_EXTENDED)
    {
        const float3 emissiveSample =
            decodeSRGB(sampleBindlessGrad(material.textures1.x, surf.uv, surf.uvDdx, surf.uvDdy).rgb);
        emissive = emissiveSample * material.emissiveOcclusion.xyz;
    }

    // Tangent-space normal mapping with Gram-Schmidt TBN orthogonalization (matches `GBuffer.hlsl`).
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

    const float ssao = gSSAO.Load(int3(pixel, 0));
    const float ao = ssao * bakedAO;

    const float3 worldPos = surf.worldPosition;
    const float3 toEye = uCameraPosition.xyz - worldPos;
    const float cameraDist = length(toEye);
    const float3 V = toEye / max(cameraDist, 0.0001f);

    // Directional sun with 4-cascade 3x3 PCF shadow maps.
    const float sunShadow = evaluateSunShadow(worldPos, N, cameraDist);
    float3 color = evaluateBRDF(
        N, V, uSunDirection.xyz, albedo, metallic, roughness, float3(1.0f, 0.96f, 0.90f) * uSunDirection.w * sunShadow
    );

    // Tiled point lights (16x16 light-cull grid).
    const uint2 lightTile = pixel / GP_LIGHT_TILE_SIZE;
    const uint tileBase = (lightTile.y * uGrid.y + lightTile.x) * GP_MAX_LIGHTS_PER_TILE;
    const uint tileLightCount = min(gLightGrid[tileBase], min(uGrid.x, GP_MAX_LIGHTS_PER_TILE - 1u));
    for (uint slot = 0u; slot < tileLightCount; ++slot)
    {
        const uint lightIndex = gLightGrid[tileBase + 1u + slot];
        const float4 positionRadius = uLightPosRadius[lightIndex];
        const float3 toLight = positionRadius.xyz - worldPos;
        const float distanceSquared = dot(toLight, toLight);
        const float attenuation = computeDistanceAttenuation(distanceSquared, positionRadius.w);
        if (attenuation > 0.0f)
        {
            const float4 colorIntensity = uLightColorIntensity[lightIndex];
            const float3 L = toLight * rsqrt(max(distanceSquared, 0.0001f));
            color += evaluateBRDF(N, V, L, albedo, metallic, roughness, colorIntensity.rgb * colorIntensity.w * attenuation);
        }
    }

    // Image-based lighting (diffuse irradiance + split-sum prefiltered specular) modulated by SSAO.
    const float NoV = max(dot(N, V), 0.0001f);
    const float3 R = reflect(-V, N);
    const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    const float3 envBRDF = envBRDFApprox(f0, roughness, NoV);
    const float3 kD = (1.0f - envBRDF) * (1.0f - metallic);

    const float2 diffUV = getIBLAtlasUV(octahedralEncode(N), 3u, uShadowParams.w);
    const float3 diffuseIrradiance = gSkyIBL.SampleLevel(gLinearClampSampler, diffUV, 0.0f).rgb;
    const float3 specularRadiance = samplePrefilteredIBL(R, roughness);
    const float specAO = computeSpecularAO(NoV, ao, roughness);

    const float3 ambient = (kD * albedo * diffuseIrradiance * ao + envBRDF * specularRadiance * specAO) * uCameraPosition.w;
    color += ambient + emissive;

    // Analytic screen-space motion vectors (matches `Velocity.hlsl:mainPS` unjittered UV delta).
    const float3 prevWorldPos = transformPoint(prevXform, surf.localPosition);
    const float4 currClip = mul(uCurrUnjitteredViewProj, float4(worldPos, 1.0f));
    const float4 prevClip = mul(uPrevUnjitteredViewProj, float4(prevWorldPos, 1.0f));
    const float2 currNDC = currClip.xy / max(abs(currClip.w), 0.00001f);
    const float2 prevNDC = prevClip.xy / max(abs(prevClip.w), 0.00001f);
    const float2 motionVector = ndcToUV(currNDC) - ndcToUV(prevNDC);

    // Emit lit HDR radiance + 5 demodulated AOVs (`baseColor`, `worldNormal`, `roughnessMetallic`, `linearDepth`,
    // `motionVectors`) for TAA, post-FX, debug views, and Phase 14 path-tracing denoising (RND-904).
    gSceneColor[pixel] = float4(color, 1.0f);
    gAovBaseColor[pixel] = float4(sqrt(max(albedo, 0.0f)), 1.0f);
    gAovWorldNormal[pixel] = float4(N * 0.5f + 0.5f, 1.0f);
    gAovRoughnessMetallic[pixel] = float4(metallic, roughness, bakedAO, 1.0f);
    gAovLinearDepth[pixel] = cameraDist;
    gAovMotionVectors[pixel] = motionVector;
}
