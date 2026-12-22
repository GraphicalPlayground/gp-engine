// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Rasterizes a card owner's mesh with the card's orthographic view into its atlas tile (the viewport). The vertex
// stage projects with the card axes themselves, so a texel holds exactly the surface `projectWorldToSurfaceCard` maps
// to it. `SurfaceCacheCapture.hlsl` clears the tile first: texels no triangle covers keep `albedo.a = 0`.

#include "/Engine/Shaders/private/gi/surfacecache/SurfaceCacheCommon.hlsli"
#include "/Engine/Shaders/private/scene/SceneDrawData.hlsli"

[[vk::binding(2)]] SamplerState gMaterialSampler;
#if GP_COMPILED_MATERIAL
[[vk::binding(9)]] ByteAddressBuffer gMaterialParameters;
#endif

#include "/Engine/Shaders/private/materials/MaterialEvaluation.hlsli"

float4 uCardCenterAndHalfDepth;
float4 uCardAxisXAndHalfWidth;
float4 uCardAxisYAndHalfHeight;
float4 uCaptureParams;    // x: material time in seconds, yzw: unused.

struct CardVSOutput
{
    float4 position                      : SV_Position;
    float3 worldPosition                 : TEXCOORD0;
    float3 worldNormal                   : TEXCOORD1;
    float4 worldTangent                  : TEXCOORD2;
    float2 uv                            : TEXCOORD3;
    nointerpolation uint materialIndex   : TEXCOORD4;
    nointerpolation float4 cardNormalAndTime : TEXCOORD5;
};

struct CardPSOutput
{
    float4 albedo      : SV_Target0;
    float4 normal      : SV_Target1;
    float4 emissive    : SV_Target2;
    float linearDepth  : SV_Target3;
};

CardVSOutput captureCardVS(VSInput input)
{
    const SceneInstanceData instance = gInstanceData[input.drawIndex];
    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[input.drawIndex];
    const uint4 streams = instance.vertexOffsets;
    const TangentFrame frame = loadVertexTangentFrame(gVertexTangentFrames, streams.y + input.vertexId);
    const float3 cardNormal = normalize(cross(uCardAxisXAndHalfWidth.xyz, uCardAxisYAndHalfHeight.xyz));

    CardVSOutput output;
    output.worldPosition =
        transformPoint(worldFromLocal, loadVertexPosition(gVertexPositions, streams.x + input.vertexId));
    const float3 delta = output.worldPosition - uCardCenterAndHalfDepth.xyz;
    // Reverse-Z: 1 on the card's front face, 0 on its back face, so `linearDepth = 1 - z`.
    output.position = float4(
        dot(delta, uCardAxisXAndHalfWidth.xyz) / uCardAxisXAndHalfWidth.w,
        dot(delta, uCardAxisYAndHalfHeight.xyz) / uCardAxisYAndHalfHeight.w,
        0.5f + 0.5f * dot(delta, cardNormal) / uCardCenterAndHalfDepth.w,
        1.0f
    );
    output.worldNormal = transformVector(worldFromLocal, frame.normal);
    output.worldTangent = float4(transformVector(worldFromLocal, frame.tangent), frame.bitangentSign);
    output.uv = loadVertexUV(gVertexUV0, streams.z + input.vertexId, instance.uv0ScaleBias);
    output.materialIndex = instance.materialIndex;
    output.cardNormalAndTime = float4(cardNormal, uCaptureParams.x);
    return output;
}

CardPSOutput captureCardPS(CardVSOutput input)
{
    SurfaceMaterialInputs inputs;
    inputs.worldPosition = input.worldPosition;
    inputs.worldPositionDdx = ddx(input.worldPosition);
    inputs.worldPositionDdy = ddy(input.worldPosition);
    inputs.uv = input.uv;
    inputs.uvDdx = ddx(input.uv);
    inputs.uvDdy = ddy(input.uv);
    inputs.time = input.cardNormalAndTime.w;

    const GpuMaterial material = gMaterialTable[input.materialIndex];
    const SurfaceMaterial surface = evaluateSurfaceMaterial(material, inputs);
    clip(surface.opacity - material.materialParams.z);

    const float normalLength = length(input.worldNormal);
    const float3 vertexNormal =
        (normalLength > 1e-4f) ? input.worldNormal / normalLength : input.cardNormalAndTime.xyz;
    const float3 normal = getSurfaceShadingNormal(
        vertexNormal, input.worldTangent, surface.tangentNormal, input.cardNormalAndTime.xyz
    );

    CardPSOutput output;
    output.albedo = float4(surface.baseColor, 1.0f);
    output.normal = float4(normal * 0.5f + 0.5f, 1.0f);
    output.emissive = float4(surface.emissive, 1.0f);
    output.linearDepth = 1.0f - input.position.z;
    return output;
}
