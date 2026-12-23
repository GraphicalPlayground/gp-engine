// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.5 Stochastic Many-Lights Pass 3: Shade Visible Samples + Spatiotemporal Denoiser.

#include "/Engine/RenderCore/lighting/BRDF.hlsli"
#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/deferred/HistoryReprojection.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"

#define GP_STOCHASTIC_LIGHTS_SPP 2u

struct StochasticLightSampleGpu
{
    uint lightIndex;
    float weight;
    float visibility;
    float lightDistance;
};

float4x4 uInvViewProj;
float4 uCameraPosAndAlpha;   // xyz = camera pos, w = temporalAlpha
uint4 uDimsAndHistory;       // xy = width/height, z = hasHistory, w = lightCount
float4 uClampParams;         // x = depthTol, y = normalMinDot, z = clampK
float4x4 uInvPrevViewProj;

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;
[[vk::binding(3)]] Texture2D<float4> gGBufferB;
[[vk::binding(4)]] Texture2D<float4> gGBufferC;
[[vk::binding(5)]] Texture2D<float2> gVelocity;
[[vk::binding(6)]] StructuredBuffer<GpuLight> gLights;
[[vk::binding(7)]] StructuredBuffer<StochasticLightSampleGpu> gLightSamples;
[[vk::binding(8)]] Texture2D<float4> gPrevDirectLighting;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutDirectLighting;
[[vk::binding(10)]] Texture2DArray<float2> gEnergyLut;   // Layered BSDF energy tables.
[[vk::binding(11)]] SamplerState gLinearClampSampler;
[[vk::binding(12)]] StructuredBuffer<GpuMaterial> gMaterialTable;
[[vk::binding(13)]] Texture2D<uint2> gAovMaterial;   // `MaterialClosures.hlsli`.
[[vk::binding(14)]] Texture2D<float> gPrevSceneDepth;

[numthreads(8, 8, 1)]
void shadeAndDenoiseCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uDimsAndHistory.x || pixel.y >= uDimsAndHistory.y)
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    if (depth <= 1e-6f)
    {
        gOutDirectLighting[pixel] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const float2 screenSize = float2(uDimsAndHistory.xy);
    const float3 worldPos = reconstructWorldPosition(pixel, screenSize, depth, uInvViewProj);
    const float3 encodedAlbedo = gGBufferA.Load(int3(pixel, 0)).rgb;
    const float3 albedo = encodedAlbedo * encodedAlbedo;
    const float3 N = normalize(gGBufferB.Load(int3(pixel, 0)).xyz * 2.0f - 1.0f);
    const float2 mr = gGBufferC.Load(int3(pixel, 0)).xy;
    const float3 V = normalize(uCameraPosAndAlpha.xyz - worldPos);
    // The same closure stack the shading passes light with, so stochastic and grid lights match on layered materials.
    float3 shadingTangent;
    const MaterialSlab slab = makeMaterialSlabFromAov(
        gMaterialTable, gAovMaterial.Load(int3(pixel, 0)), albedo, mr.x, mr.y, shadingTangent
    );
    const MaterialLayersContext layers =
        prepareMaterialLayers(slab, N, V, shadingTangent, gEnergyLut, gLinearClampSampler);

    const uint baseSlot = (pixel.y * uDimsAndHistory.x + pixel.x) * GP_STOCHASTIC_LIGHTS_SPP;
    float3 directRadiance = float3(0.0f, 0.0f, 0.0f);

    [unroll]
    for (uint s = 0u; s < GP_STOCHASTIC_LIGHTS_SPP; ++s)
    {
        const StochasticLightSampleGpu samp = gLightSamples[baseSlot + s];
        if (samp.lightIndex == 0xFFFFFFFFu || samp.lightIndex >= uDimsAndHistory.w || samp.visibility <= 0.0f)
        {
            continue;
        }
        const LightRadiance lr = evaluateLightRadiance(gLights[samp.lightIndex], worldPos);
        const float3 brdfEval =
            evaluateMaterialLayers(layers, V, lr.L, gEnergyLut, gLinearClampSampler) * lr.irradiance;
        directRadiance += brdfEval * samp.weight * samp.visibility;
    }
    directRadiance /= float(GP_STOCHASTIC_LIGHTS_SPP);

    if (uDimsAndHistory.z != 0u)
    {
        const float2 uv = (float2(pixel) + 0.5f) / screenSize;
        const float2 velocity = gVelocity.Load(int3(pixel, 0));
        int2 prevPx;
        if (findPreviousSurfacePixel(
                uv - velocity, screenSize, worldPos, N, gPrevSceneDepth, uInvPrevViewProj, prevPx
            ))
        {
            const float3 prevCol = gPrevDirectLighting.Load(int3(prevPx, 0)).rgb;
            const float3 clampHi = max(directRadiance * (1.0f + uClampParams.z) + 0.1f, float3(0.1f, 0.1f, 0.1f));
            const float3 clampedPrev = clamp(prevCol, float3(0.0f, 0.0f, 0.0f), clampHi);
            const float motionBoost = saturate(length(velocity) * 20.0f);
            const float alpha = lerp(saturate(uCameraPosAndAlpha.w), 0.85f, motionBoost);
            directRadiance = lerp(clampedPrev, directRadiance, alpha);
        }
    }

    gOutDirectLighting[pixel] = float4(max(directRadiance, 0.0f), 1.0f);
}
