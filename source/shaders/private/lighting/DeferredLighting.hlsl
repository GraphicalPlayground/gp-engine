// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Deferred lighting (compute). One thread per pixel in 16x16 groups; each pixel walks the light list of the froxel
// that holds it (`LightGridCommon.hlsli`), and a 64x64 px grid tile keeps neighboring threads on the same list.
//
// Shading model: metallic-roughness PBR.
//   specular = D_GGX * V_SmithGGXCorrelated * F_Schlick   (Cook-Torrance, with the 1 / (4 NoL NoV) folded into V)
//   diffuse  = (1 - F) * (1 - metallic) * albedo / pi    (Lambert)
// Lights: every directional light (the first, the sun, with 4-cascade 3x3 PCF shadow maps), froxel-culled point and
//         spot lights (`LightEvaluation.hlsli`), and prefiltered SkyIBL modulated by SSAO and roughness-dependent
//         specular occlusion.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"

float4x4 uInvViewProj;
float4x4 uCascadeViewProj[GP_SHADOW_CASCADE_COUNT];
float4 uCascadeSplits;      // x, y, z, w: world-space far distance of cascades 0..3 from the camera.
float4 uShadowParams;       // x: shadow map texel size (1 / size), y: normal bias, z: depth bias, w: IBL quadrant texels.
float4 uCameraPosition;     // xyz: eye, w: ambient intensity.
uint4 uTargetSize;          // xy: target width and height in pixels.
LightGridParams uLightGrid;

[[vk::binding(1)]] Texture2D<float4> gGBufferA;
[[vk::binding(2)]] Texture2D<float4> gGBufferB;
[[vk::binding(3)]] Texture2D<float4> gGBufferC;
[[vk::binding(4)]] Texture2D<float4> gGBufferD;
[[vk::binding(5)]] Texture2D<float> gSceneDepth;
[[vk::binding(6)]] StructuredBuffer<uint2> gLightGridCells;
[[vk::binding(7)]] Texture2D<float> gShadowCascade0;
[[vk::binding(8)]] Texture2D<float> gShadowCascade1;
[[vk::binding(9)]] Texture2D<float> gShadowCascade2;
[[vk::binding(10)]] Texture2D<float> gShadowCascade3;
[[vk::binding(11)]] Texture2D<float> gSSAO;
[[vk::binding(12)]] Texture2D<float4> gSkyIBL;
[[vk::binding(13)]] SamplerState gLinearClampSampler;
[[vk::binding(14)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gSceneColor;
[[vk::binding(15)]] StructuredBuffer<uint> gLightGridIndices;
[[vk::binding(16)]] StructuredBuffer<GpuLight> gLights;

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

// Analytical split-sum environment BRDF approximation (Lazarov / Karis).
float3 envBRDFApprox(float3 f0, float roughness, float NoV)
{
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    const float4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28f * NoV)) * r.x + r.y;
    const float2 ab = float2(-1.04f, 1.04f) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// Roughness-aware specular occlusion derived from diffuse AO (Lagarde).
float computeSpecularAO(float NoV, float ao, float roughness)
{
    return saturate(pow(NoV + ao, exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);
}

// Samples one shadow cascade texel by index.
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

// Evaluates 3x3 PCF visibility for one shadow cascade.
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

// Selects the tightest cascade covering `cameraDist` and fades smoothly to lit at the far shadow boundary.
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

// Samples the 4-quadrant octahedral SkyIBL atlas, blending smoothly between roughness bands.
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

// Radiance reflected toward V by one light of incoming irradiance `lightColor * NoL` along L.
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

    // Perceptual roughness squared; clamped so a mirror-smooth surface keeps a visible highlight.
    const float alpha = max(roughness * roughness, 0.002f);
    const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    const float3 F = fresnelSchlick(VoH, f0);
    const float3 specular = distributionGGX(NoH, alpha) * visibilitySmithGGXCorrelated(NoV, NoL, alpha) * F;
    const float3 diffuse = (1.0f - F) * (1.0f - metallic) * albedo / kPi;
    return (diffuse + specular) * lightColor * NoL;
}

[numthreads(GP_SCREEN_TILE_SIZE, GP_SCREEN_TILE_SIZE, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (any(pixel >= uTargetSize.xy))
    {
        return;
    }

    const float2 targetSize = float2(uTargetSize.xy);
    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0f)
    {
        // Sky background sampled from quadrant 0 of the SkyIBL atlas so reflections and sky match identically.
        const float3 farPoint = reconstructWorldPosition(pixel, targetSize, 0.0f, uInvViewProj);
        const float3 viewDir = normalize(farPoint - uCameraPosition.xyz);
        const float2 skyUV = getIBLAtlasUV(octahedralEncode(viewDir), 0u, uShadowParams.w);
        const float3 sky = gSkyIBL.SampleLevel(gLinearClampSampler, skyUV, 0.0f).rgb;
        gSceneColor[pixel] = float4(sky, 1.0f);
        return;
    }

    const float3 encodedAlbedo = gGBufferA.Load(int3(pixel, 0)).rgb;
    const float3 albedo = encodedAlbedo * encodedAlbedo;
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const float3 gbufferC = gGBufferC.Load(int3(pixel, 0)).xyz;
    const float metallic = gbufferC.x;
    const float roughness = gbufferC.y;
    const float bakedAO = gbufferC.z;
    const float3 emissive = gGBufferD.Load(int3(pixel, 0)).rgb;
    const float ssao = gSSAO.Load(int3(pixel, 0));
    const float ao = ssao * bakedAO;

    const float3 worldPos = reconstructWorldPosition(pixel, targetSize, depth, uInvViewProj);
    const float3 toEye = uCameraPosition.xyz - worldPos;
    const float cameraDist = length(toEye);
    const float3 V = toEye / max(cameraDist, 0.0001f);

    // Directional lights light every pixel; the first one is the sun and the only one with shadow maps.
    float3 color = float3(0.0f, 0.0f, 0.0f);
    for (uint lightIndex = 0u; lightIndex < uLightGrid.lights.x; ++lightIndex)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[lightIndex], worldPos);
        const float shadow = (lightIndex == 0u) ? evaluateSunShadow(worldPos, N, cameraDist) : 1.0f;
        color += evaluateBRDF(N, V, lightSample.L, albedo, metallic, roughness, lightSample.irradiance * shadow);
    }

    // Point and spot lights listed by the froxel holding this pixel.
    const uint2 cellRange = gLightGridCells[computeLightGridCellIndexAtPixel(uLightGrid, pixel, worldPos)];
    for (uint slot = 0u; slot < cellRange.y; ++slot)
    {
        const LightRadiance lightSample = evaluateLightRadiance(gLights[gLightGridIndices[cellRange.x + slot]], worldPos);
        if (any(lightSample.irradiance > 0.0f))
        {
            color += evaluateBRDF(N, V, lightSample.L, albedo, metallic, roughness, lightSample.irradiance);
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

    gSceneColor[pixel] = float4(color, 1.0f);
}
