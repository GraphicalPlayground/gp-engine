// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// G-buffer pass: writes the surface attributes the lighting pass needs, once per visible pixel.
//
// | Target   | Format          | RGB                                  | A        |
// | :------- | :-------------- | :----------------------------------- | :------- |
// | GBufferA | R8G8B8A8_UNorm  | base color, sqrt-encoded (linear^.5) | unused   |
// | GBufferB | R10G10B10A2     | world normal * 0.5 + 0.5             | unused   |
// | GBufferC | R8G8B8A8_UNorm  | metallic, roughness, unused          | unused   |
//
// The square-root encoding spends the 8 bits where the eye sees banding (darks); the lighting pass squares it back.

#include "SceneGeometry.hlsli"

[[vk::binding(0)]] Texture2D gBaseColorTexture;
[[vk::binding(1)]] SamplerState gMaterialSampler;
[[vk::binding(2)]] Texture2D gMetallicRoughnessTexture;

struct GBufferOutput
{
    float4 gbufferA : SV_Target0;
    float4 gbufferB : SV_Target1;
    float4 gbufferC : SV_Target2;
};

GBufferOutput mainPS(VSOutput input)
{
    const float4 baseColorSample = gBaseColorTexture.Sample(gMaterialSampler, input.uv);
    clip(baseColorSample.a * input.baseColorFactor.a - input.materialParams.z);

    // The loader stores sRGB-encoded texels in a UNorm texture: decode them to linear here.
    const float3 baseColor = pow(baseColorSample.rgb, 2.2f) * input.baseColorFactor.rgb;

    // glTF packs roughness in G and metallic in B; the material factors scale them.
    const float4 metallicRoughness = gMetallicRoughnessTexture.Sample(gMaterialSampler, input.uv);
    const float metallic = saturate(metallicRoughness.b * input.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * input.materialParams.y);

    // Missing normals arrive as zero: fall back to "up" instead of normalizing a null vector.
    const float normalLength = length(input.worldNormal);
    const float3 N = (normalLength > 0.0001f) ? input.worldNormal / normalLength : float3(0.0f, 1.0f, 0.0f);

    GBufferOutput output;
    output.gbufferA = float4(sqrt(baseColor), 1.0f);
    output.gbufferB = float4(N * 0.5f + 0.5f, 1.0f);
    output.gbufferC = float4(metallic, roughness, 0.0f, 1.0f);
    return output;
}
