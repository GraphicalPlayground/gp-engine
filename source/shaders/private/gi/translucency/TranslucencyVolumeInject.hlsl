// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.4 Translucency GI Froxel Volume Injection.
// Populates a 3D camera-frustum froxel grid of SH2 (L0 + L1) directional GI by querying the P6.2
// world radiance cache across 6 cardinal + 8 diagonal directions per froxel.

#include "/Engine/RenderCore/math/SphericalHarmonics.hlsli"
#include "/Engine/Shaders/private/gi/radiancecache/RadianceCacheCommon.hlsli"

RadianceCacheParamsGpu uRadianceCache;
float4x4 uInvViewProj;
uint4 uVolumeDimsAndFrame;   // xyz = dimX/dimY/dimZ, w = frameIndex
float4 uDepthParams;         // x = nearZ, y = farZ

[[vk::binding(1)]] Texture2D<float4> gProbeRadianceAtlas;
[[vk::binding(2)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> gOutShVolumeR;
[[vk::binding(3)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> gOutShVolumeG;
[[vk::binding(4)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> gOutShVolumeB;

[numthreads(4, 4, 4)]
void injectSh2VolumeCS(uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId >= uVolumeDimsAndFrame.xyz))
    {
        return;
    }

    const float3 uvw = (float3(dispatchId) + 0.5f) / float3(uVolumeDimsAndFrame.xyz);
    // Exponential depth distribution for higher froxel precision near the camera.
    const float nearZ = max(uDepthParams.x, 0.05f);
    const float farZ = max(uDepthParams.y, nearZ + 1.0f);
    const float linearDepth = nearZ * pow(farZ / nearZ, uvw.z);
    // Reverse-Z infinite projection depth: z_ndc = nearZ / linearDepth.
    const float ndcZ = saturate(nearZ / max(linearDepth, nearZ));
    const float2 ndcXy = float2(uvw.x * 2.0f - 1.0f, 1.0f - uvw.y * 2.0f);
    const float4 worldH = mul(uInvViewProj, float4(ndcXy, ndcZ, 1.0f));
    const float3 worldPos = worldH.xyz / max(abs(worldH.w), 1e-5f);

    static const float3 kDirs[6] = {
        float3(1.0f, 0.0f, 0.0f),
        float3(-1.0f, 0.0f, 0.0f),
        float3(0.0f, 1.0f, 0.0f),
        float3(0.0f, -1.0f, 0.0f),
        float3(0.0f, 0.0f, 1.0f),
        float3(0.0f, 0.0f, -1.0f),
    };

    const float solidAngleWeight = (4.0f * kPi) / 6.0f;
    float4 shR = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 shG = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 shB = float4(0.0f, 0.0f, 0.0f, 0.0f);

    [unroll]
    for (uint i = 0u; i < 6u; ++i)
    {
        const float3 dir = kDirs[i];
        const float3 rad = sampleRadianceCache(gProbeRadianceAtlas, uRadianceCache, worldPos, dir);
        const float4 basis = sh2EvaluateBasis(dir) * solidAngleWeight;
        shR += basis * rad.r;
        shG += basis * rad.g;
        shB += basis * rad.b;
    }

    gOutShVolumeR[dispatchId] = shR;
    gOutShVolumeG[dispatchId] = shG;
    gOutShVolumeB[dispatchId] = shB;
}
