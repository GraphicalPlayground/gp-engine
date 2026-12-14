// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `ClusterRaster.tests.cpp`: shades the varyings of `virtualgeometry/ClusterGeometry.hlsl` (`mainVS` and
// `mainMS`) into one color, so a pixel-exact compare of the two paths proves they emit the same normal, UV and material
// for every pixel.

/// Subset of `ClusterGeometry.hlsl`'s `VSOutput`; locations must match it (`worldTangent` at TEXCOORD2 is unused).
struct ParityInput
{
    float4 position                    : SV_Position;
    float3 worldNormal                 : TEXCOORD0;
    float2 uv                          : TEXCOORD1;
    nointerpolation uint materialIndex : TEXCOORD3;
};

float4 mainPS(ParityInput input) : SV_Target0
{
    const float3 normalColor = normalize(input.worldNormal) * 0.5f + 0.5f;
    const float materialScale = float((input.materialIndex & 3u) + 1u) * 0.25f;
    return float4(
        normalColor.x * materialScale,
        normalColor.y * (0.5f + 0.5f * input.uv.x),
        normalColor.z * (0.5f + 0.5f * input.uv.y),
        1.0f
    );
}
