// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// G-buffer pass: writes the surface attributes the lighting pass needs, once per visible pixel (4 MRTs).
// Reads `GpuMaterial` by index from `gMaterialTable` and samples textures from the global bindless heap (set 5).
//
// | Target   | Format             | RGB                                   | A      |
// | :------- | :----------------- | :------------------------------------ | :----- |
// | GBufferA | R8G8B8A8_UNorm     | base color, sqrt-encoded (linear^.5)  | unused |
// | GBufferB | R10G10B10A2_UNorm  | normal-mapped world normal * 0.5 + 0.5| unused |
// | GBufferC | R8G8B8A8_UNorm     | metallic, roughness, baked AO         | unused |
// | GBufferD | R16G16B16A16_Float | linear HDR emissive radiance          | unused |
// | GBufferE | R32G32_UInt        | material index + 1, octahedral tangent (`MaterialClosures.hlsli`)  |

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/materials/MaterialClosures.hlsli"
#include "/Engine/Shaders/private/scene/SceneGeometry.hlsli"

struct GBufferOutput
{
    float4 gbufferA : SV_Target0;
    float4 gbufferB : SV_Target1;
    float4 gbufferC : SV_Target2;
    float4 gbufferD : SV_Target3;
    uint2 gbufferE : SV_Target4;
};

GBufferOutput mainPS(VSOutput input)
{
    const GpuMaterial material = gMaterialTable[input.materialIndex];

    const float4 baseColorSample = sampleBindless(material.textures0.x, gMaterialSampler, input.uv);
    clip(baseColorSample.a * material.baseColorFactor.a - material.materialParams.z);

    // Base color and emissive textures have sRGB views, so samples are linear already.
    const float3 baseColor = baseColorSample.rgb * material.baseColorFactor.rgb;

    // glTF packs roughness in G and metallic in B; the material factors scale them.
    const float4 metallicRoughness = sampleBindless(material.textures0.y, gMaterialSampler, input.uv);
    const float metallic = saturate(metallicRoughness.b * material.materialParams.x);
    const float roughness = saturate(metallicRoughness.g * material.materialParams.y);

    // Baked ambient occlusion lives in the R channel, blended toward 1.0 by `occlusionStrength`.
    const float rawAO = sampleBindless(material.textures0.w, gMaterialSampler, input.uv).r;
    const float bakedAO = lerp(1.0f, rawAO, saturate(material.emissiveOcclusion.w));

    // Linear HDR emissive radiance (preserved in RGBA16F so HDR emissive strength feeds bloom cleanly).
    const float3 emissiveSample = sampleBindless(material.textures1.x, gMaterialSampler, input.uv).rgb;
    const float3 emissive = emissiveSample * material.emissiveOcclusion.xyz;

    // Tangent-space normal mapping with Gram-Schmidt TBN orthogonalization; maps 128/255 to exact 0.0.
    const float normalLength = length(input.worldNormal);
    const float3 geomN = (normalLength > 0.0001f) ? (input.worldNormal / normalLength) : float3(0.0f, 1.0f, 0.0f);
    float3 N = geomN;
    float3 shadingTangent = float3(0.0f, 0.0f, 0.0f);

    const float3 rawT = input.worldTangent.xyz - geomN * dot(input.worldTangent.xyz, geomN);
    const float tangentLength = length(rawT);
    if (tangentLength > 0.0001f)
    {
        const float3 T = rawT / tangentLength;
        const float tangentSign = (input.worldTangent.w < 0.0f) ? -1.0f : 1.0f;
        const float3 B = cross(geomN, T) * tangentSign;
        shadingTangent = getMaterialAnisotropyTangent(material, T, B);

        // Cooked normal maps are two-channel (BC5 or RG of RGBA8): Z is rebuilt from the unit-length constraint.
        float3 tsNormal;
        tsNormal.xy =
            sampleBindless(material.textures0.z, gMaterialSampler, input.uv).xy * (255.0f / 127.0f) - (128.0f / 127.0f);
        tsNormal.z = sqrt(saturate(1.0f - dot(tsNormal.xy, tsNormal.xy)));
        tsNormal.xy *= material.materialParams.w;
        const float tsLen = length(tsNormal);
        if (tsLen > 0.0001f)
        {
            tsNormal /= tsLen;
            N = normalize(T * tsNormal.x + B * tsNormal.y + geomN * tsNormal.z);
        }
    }

    // Screen derivatives span the triangle's plane; down x right points at the viewer. The view vector itself is not
    // bound here, so a normal that leans away on a front face stays as it is.
    const float3 towardViewer = cross(ddy(input.worldPosition), ddx(input.worldPosition));
    N *= (dot(towardViewer, geomN) < 0.0f) ? -1.0f : 1.0f;

    GBufferOutput output;
    output.gbufferA = float4(sqrt(max(baseColor, 0.0f)), 1.0f);
    output.gbufferB = float4(N * 0.5f + 0.5f, 1.0f);
    output.gbufferC = float4(metallic, roughness, bakedAO, 1.0f);
    output.gbufferD = float4(emissive, 1.0f);
    // The tangent is re-projected onto the normal-mapped `N` here so the lighting pass decodes a usable frame.
    const float3 projectedTangent = shadingTangent - N * dot(shadingTangent, N);
    const float projectedLength = length(projectedTangent);
    output.gbufferE = packMaterialAov(
        input.materialIndex, (projectedLength > 0.0001f) ? projectedTangent / projectedLength : float3(0.0f, 1.0f, 0.0f)
    );
    return output;
}
