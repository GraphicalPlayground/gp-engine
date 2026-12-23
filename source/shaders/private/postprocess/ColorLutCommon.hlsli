// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Shaper and encoding shared by the pass that bakes the color LUT and the one that reads it.

#pragma once

#define GP_COLOR_LUT_SIZE 32

// Scene color, exposed, up to 64 times white. `log2(1 + 512 x)` spends the entries like the eye does and maps 0 to 0.
static const float kColorLutShaperScale = 512.0f;
static const float kColorLutShaperRange = 15.0000440f;   // log2(1 + 512 * 64)

float3 encodeColorLutInput(float3 exposedColor)
{
    return saturate(log2(1.0f + kColorLutShaperScale * max(exposedColor, 0.0f)) / kColorLutShaperRange);
}

float3 decodeColorLutInput(float3 coordinate)
{
    return (exp2(coordinate * kColorLutShaperRange) - 1.0f) / kColorLutShaperScale;
}

// Entries hold display light to the power 1/2.4, which is close to a straight line between two of them.
float3 encodeColorLutOutput(float3 displayLight)
{
    return pow(max(displayLight, 0.0f), 1.0f / 2.4f);
}

float3 decodeColorLutOutput(float3 entry)
{
    return pow(max(entry, 0.0f), 2.4f);
}
