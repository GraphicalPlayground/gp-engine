// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_TRANSLUCENCY_VOLUME_SAMPLE_HLSLI
#define GP_TRANSLUCENCY_VOLUME_SAMPLE_HLSLI

#include "/Engine/RenderCore/math/SphericalHarmonics.hlsli"

/// @brief Evaluates directional GI irradiance for glass and particles from the 3D froxel SH2 volume.
float3 sampleTranslucencyVolumeIrradiance(
    Texture3D<float4> shVolumeR,
    Texture3D<float4> shVolumeG,
    Texture3D<float4> shVolumeB,
    SamplerState linearClampSampler,
    float2 screenUv,
    float linearDepth,
    float nearZ,
    float farZ,
    float3 worldNormal
)
{
    const float zSlice = saturate(log(max(linearDepth, nearZ) / max(nearZ, 1e-4f)) / log(max(farZ / max(nearZ, 1e-4f), 1.001f)));
    const float3 uvw = float3(saturate(screenUv), zSlice);
    const float4 shR = shVolumeR.SampleLevel(linearClampSampler, uvw, 0.0f);
    const float4 shG = shVolumeG.SampleLevel(linearClampSampler, uvw, 0.0f);
    const float4 shB = shVolumeB.SampleLevel(linearClampSampler, uvw, 0.0f);
    const float3 n = normalize(worldNormal);
    return float3(
        sh2EvaluateIrradiance(shR, n),
        sh2EvaluateIrradiance(shG, n),
        sh2EvaluateIrradiance(shB, n)
    );
}

#endif   // GP_TRANSLUCENCY_VOLUME_SAMPLE_HLSLI
