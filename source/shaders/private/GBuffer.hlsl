// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// G-buffer pass: writes the surface attributes the lighting pass needs, once per visible pixel (4 MRTs).
//
// | Target   | Format             | RGB                                   | A      |
// | :------- | :----------------- | :------------------------------------ | :----- |
// | GBufferA | R8G8B8A8_UNorm     | base color, sqrt-encoded (linear^.5)  | unused |
// | GBufferB | R10G10B10A2_UNorm  | normal-mapped world normal * 0.5 + 0.5| unused |
// | GBufferC | R8G8B8A8_UNorm     | metallic, roughness, baked AO         | unused |
// | GBufferD | R16G16B16A16_Float | linear HDR emissive radiance          | unused |

#include "DeferredCommon.hlsli"
#include "SceneGeometry.hlsli"

[[vk::binding(0)]] Texture2D gBaseColorTexture;
[[vk::binding(1)]] SamplerState gMaterialSampler;
[[vk::binding(2)]] Texture2D gMetallicRoughnessTexture;
[[vk::binding(3)]] Texture2D gNormalTexture;
[[vk::binding(4)]] Texture2D gOcclusionTexture;
[[vk::binding(5)]] Texture2D gEmissiveTexture;

struct GBufferOutput
{
    float4 gbufferA : SV_Target0;
    float4 gbufferB : SV_Target1;
    float4 gbufferC : SV_Target2;
    float4 gbufferD : SV_Target3;
};

GBufferOutput mainPS(VSOutput input)
{
    const float4 baseColorSample = gBaseColorTexture.Sample(gMaterialSampler, input.uv);
    clip(baseColorSample.a * input.baseColorFactor.a - input.materialParams.z);

    // glTF stores base color and emissive as sRGB-encoded UNorm textures: decode them to linear here.
    const float3 baseColor = decodeSRGB(baseColorSample.rgb) * input.baseColorFactor.rgb;

    // glTF packs roughness in G and metallic in B; the material factors scale them.
    const float4 metallicRoughness = gMetallicRoughnessTexture.Sample(gMaterialSampler, input.uv);
    const float metallic = saturate(metallicRoughness.b * input.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * input.materialParams.y);

    // Baked ambient occlusion lives in the R channel, blended toward 1.0 by `occlusionStrength`.
    const float rawAO = gOcclusionTexture.Sample(gMaterialSampler, input.uv).r;
    const float bakedAO = lerp(1.0f, rawAO, saturate(input.emissiveOcclusion.w));

    // Linear HDR emissive radiance (preserved in RGBA16F so HDR emissive strength feeds bloom cleanly).
    const float3 emissiveSample = decodeSRGB(gEmissiveTexture.Sample(gMaterialSampler, input.uv).rgb);
    const float3 emissive = emissiveSample * input.emissiveOcclusion.xyz;

    // Tangent-space normal mapping with Gram-Schmidt TBN orthogonalization; maps 128/255 to exact 0.0.
    const float normalLength = length(input.worldNormal);
    const float3 geomN = (normalLength > 0.0001f) ? (input.worldNormal / normalLength) : float3(0.0f, 1.0f, 0.0f);
    float3 N = geomN;

    const float3 rawT = input.worldTangent.xyz - geomN * dot(input.worldTangent.xyz, geomN);
    const float tangentLength = length(rawT);
    if (tangentLength > 0.0001f)
    {
        const float3 T = rawT / tangentLength;
        const float tangentSign = (input.worldTangent.w < 0.0f) ? -1.0f : 1.0f;
        const float3 B = cross(geomN, T) * tangentSign;

        float3 tsNormal = gNormalTexture.Sample(gMaterialSampler, input.uv).xyz * (255.0f / 127.0f) - (128.0f / 127.0f);
        tsNormal.xy *= input.materialParams.w;
        const float tsLen = length(tsNormal);
        if (tsLen > 0.0001f)
        {
            tsNormal /= tsLen;
            N = normalize(T * tsNormal.x + B * tsNormal.y + geomN * tsNormal.z);
        }
    }

    GBufferOutput output;
    output.gbufferA = float4(sqrt(max(baseColor, 0.0f)), 1.0f);
    output.gbufferB = float4(N * 0.5f + 0.5f, 1.0f);
    output.gbufferC = float4(metallic, roughness, bakedAO, 1.0f);
    output.gbufferD = float4(emissive, 1.0f);
    return output;
}
