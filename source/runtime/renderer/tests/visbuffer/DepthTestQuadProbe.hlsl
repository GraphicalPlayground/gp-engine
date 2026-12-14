// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Test probe for `VisBufferDepthExport.tests.cpp`: draws a fullscreen triangle at a constant Reverse-Z depth
// (`uDepthParams.x`) to verify hardware depth-testing of translucency / decal passes against exported `SceneDepth`.

float4 uDepthParams;   // x: clip-space Reverse-Z depth in [0, 1], yzw: unused.

float4 mainVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 uv = float2((vertexId << 1u) & 2u, vertexId & 2u);
    return float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), uDepthParams.x, 1.0f);
}

uint mainPS() : SV_Target0
{
    return 1u;
}
