// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Depth pre-pass: lays down the final depth so the G-buffer pass shades each pixel exactly once (depth test `Equal`).
// Alpha-masked texels are clipped here too, otherwise their depth would hide what is behind them.

#include "SceneGeometry.hlsli"

[[vk::binding(0)]] Texture2D gBaseColorTexture;
[[vk::binding(1)]] SamplerState gMaterialSampler;

void mainPS(VSOutput input)
{
    const float alpha = gBaseColorTexture.Sample(gMaterialSampler, input.uv).a * input.baseColorFactor.a;
    clip(alpha - input.materialParams.z);
}
