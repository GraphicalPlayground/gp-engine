// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Editor gizmos: flat-colored, unlit geometry drawn by the forward overlay pass after the tonemap, so the color is
// written as-is into the display target. Depth-tested against the scene depth, never written.

float4x4 uMVP;
float4 uColor;

struct VSOutput
{
    float4 position : SV_Position;
    nointerpolation float4 color : TEXCOORD0;
};

VSOutput mainVS(float3 position : POSITION)
{
    VSOutput output;
    output.position = mul(uMVP, float4(position, 1.0f));
    output.color = uColor;
    return output;
}

float4 mainPS(VSOutput input) : SV_Target0
{
    return input.color;
}
