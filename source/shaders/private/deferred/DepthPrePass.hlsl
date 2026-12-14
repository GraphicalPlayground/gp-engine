// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Depth pre-pass: lays down the final depth so the G-buffer pass shades each pixel exactly once (depth test `Equal`).
// Alpha-masked texels are clipped here too, otherwise their depth would hide what is behind them.

#include "/Engine/Shaders/private/scene/SceneGeometry.hlsli"

void mainPS(VSOutput input)
{
    const GpuMaterial material = gMaterialTable[input.materialIndex];
    if (material.materialParams.z > 0.0f)
    {
        const float alpha = sampleBindless(material.textures0.x, gMaterialSampler, input.uv).a * material.baseColorFactor.a;
        clip(alpha - material.materialParams.z);
    }
}
