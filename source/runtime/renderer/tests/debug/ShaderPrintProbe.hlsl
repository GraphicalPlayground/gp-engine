// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `ShaderPrint.tests.cpp`: one thread sends through the shipped `ShaderPrint.hlsli` API.
//   mode 0: one call of every printer (rows 0..4), one line and one box.
//   mode 1: the value 42 at cell (1, 1) in white and one red line, for the overlay raster test.

#include "/Engine/Shaders/private/debug/ShaderPrint.hlsli"

// `$Globals`: x mode.
uint4 uProbeParams;

[[vk::binding(1)]] RWStructuredBuffer<uint> gShaderPrint;

[numthreads(1, 1, 1)]
void mainCS()
{
    const float4 white = float4(1.0f, 1.0f, 1.0f, 1.0f);
    const float4 red = float4(1.0f, 0.0f, 0.0f, 1.0f);
    if (uProbeParams.x == 1u)
    {
        shaderPrintUint(gShaderPrint, uint2(1u, 1u), 42u, white);
        shaderPrintLine(gShaderPrint, float3(-0.5f, -0.5f, 0.5f), float3(0.5f, -0.5f, 0.5f), red);
        return;
    }
    shaderPrintUint(gShaderPrint, uint2(0u, 0u), 1234u, white);
    shaderPrintInt(gShaderPrint, uint2(0u, 1u), -7, white);
    shaderPrintFloat(gShaderPrint, uint2(0u, 2u), 2.5f, white);
    shaderPrintFloat(gShaderPrint, uint2(0u, 3u), -0.9996f, white);
    shaderPrintChar(gShaderPrint, uint2(0u, 4u), 97u, red);
    shaderPrintLine(gShaderPrint, float3(1.0f, 2.0f, 3.0f), float3(4.0f, 5.0f, 6.0f), red);
    shaderPrintBox(gShaderPrint, float3(0.0f, 0.0f, 0.0f), float3(1.0f, 2.0f, 3.0f), white);
}
