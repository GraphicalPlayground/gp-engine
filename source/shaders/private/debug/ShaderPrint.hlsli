// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Shader print (`renderer/debug/ShaderPrint.hpp`): any shader can draw world-space lines and print values on a grid
// of 8x8-pixel character cells; the overlay is composited over the final image. Every function takes the print buffer
// (bound as `RWStructuredBuffer<uint>`), so each shader picks its own binding. Layout, mirrored by `ShaderPrint.hpp`:
//   [0]                      lineWriteTotal
//   [1]                      glyphWriteTotal
//   [2..3]                   reserved
//   [4 + 8 * i .. +7]        line i      `{ a.xyz, colorRGBA8, b.xyz, 0 }`
//   [kGlyphsWord + 2 * i]    glyph i     `{ cellX | cellY << 12 | character << 24, colorRGBA8 }`
// Sends past a capacity are counted and dropped. Colors are display-referred (sRGB) values.

#pragma once

static const uint kShaderPrintHeaderWords = 4u;
static const uint kShaderPrintLineCountWord = 0u;
static const uint kShaderPrintGlyphCountWord = 1u;
static const uint kShaderPrintLineWords = 8u;
static const uint kShaderPrintGlyphWords = 2u;
static const uint kShaderPrintMaxLines = 4096u;
static const uint kShaderPrintMaxGlyphs = 4096u;
static const uint kShaderPrintGlyphsWord = kShaderPrintHeaderWords + kShaderPrintMaxLines * kShaderPrintLineWords;
static const uint kShaderPrintCellSize = 8u;

// ASCII codes used by the number printers.
static const uint kShaderPrintCharMinus = 45u;
static const uint kShaderPrintCharDot = 46u;
static const uint kShaderPrintCharZero = 48u;
static const uint kShaderPrintCharA = 65u;
static const uint kShaderPrintCharF = 70u;
static const uint kShaderPrintCharI = 73u;
static const uint kShaderPrintCharN = 78u;

/// Packs a [0, 1] color into RGBA8 (red in the low byte).
uint shaderPrintPackColor(float4 color)
{
    const uint4 bytes = uint4(saturate(color) * 255.0f + 0.5f);
    return bytes.r | (bytes.g << 8u) | (bytes.b << 16u) | (bytes.a << 24u);
}

/// Unpacks `shaderPrintPackColor`.
float4 shaderPrintUnpackColor(uint packed)
{
    return float4(packed & 0xFFu, (packed >> 8u) & 0xFFu, (packed >> 16u) & 0xFFu, packed >> 24u) / 255.0f;
}

/// Draws a world-space line from `a` to `b`.
void shaderPrintLine(RWStructuredBuffer<uint> buffer, float3 a, float3 b, float4 color)
{
    uint slot = 0u;
    InterlockedAdd(buffer[kShaderPrintLineCountWord], 1u, slot);
    if (slot >= kShaderPrintMaxLines)
    {
        return;
    }
    const uint base = kShaderPrintHeaderWords + slot * kShaderPrintLineWords;
    buffer[base + 0u] = asuint(a.x);
    buffer[base + 1u] = asuint(a.y);
    buffer[base + 2u] = asuint(a.z);
    buffer[base + 3u] = shaderPrintPackColor(color);
    buffer[base + 4u] = asuint(b.x);
    buffer[base + 5u] = asuint(b.y);
    buffer[base + 6u] = asuint(b.z);
    buffer[base + 7u] = 0u;
}

/// Draws the 12 edges of the world-space axis-aligned box `[lo, hi]`.
void shaderPrintBox(RWStructuredBuffer<uint> buffer, float3 lo, float3 hi, float4 color)
{
    for (uint axis = 0u; axis < 3u; ++axis)
    {
        // The four edges along `axis` start at the corners whose `axis` coordinate is `lo`.
        for (uint corner = 0u; corner < 4u; ++corner)
        {
            float3 start = lo;
            const uint u = (axis + 1u) % 3u;
            const uint v = (axis + 2u) % 3u;
            start[u] = ((corner & 1u) != 0u) ? hi[u] : lo[u];
            start[v] = ((corner & 2u) != 0u) ? hi[v] : lo[v];
            float3 end = start;
            end[axis] = hi[axis];
            shaderPrintLine(buffer, start, end, color);
        }
    }
}

/// Prints one character at `cell` (column, row of 8x8-pixel cells from the top-left corner).
/// Returns the next cell on the same row.
uint2 shaderPrintChar(RWStructuredBuffer<uint> buffer, uint2 cell, uint character, float4 color)
{
    uint slot = 0u;
    InterlockedAdd(buffer[kShaderPrintGlyphCountWord], 1u, slot);
    if (slot < kShaderPrintMaxGlyphs)
    {
        const uint base = kShaderPrintGlyphsWord + slot * kShaderPrintGlyphWords;
        buffer[base] = (cell.x & 0xFFFu) | ((cell.y & 0xFFFu) << 12u) | ((character & 0xFFu) << 24u);
        buffer[base + 1u] = shaderPrintPackColor(color);
    }
    return uint2(cell.x + 1u, cell.y);
}

/// Prints `value` in decimal. Returns the cell after the last digit.
uint2 shaderPrintUint(RWStructuredBuffer<uint> buffer, uint2 cell, uint value, float4 color)
{
    uint digits = 1u;
    for (uint rest = value / 10u; rest != 0u; rest /= 10u)
    {
        ++digits;
    }
    uint remaining = value;
    for (uint i = 0u; i < digits; ++i)
    {
        shaderPrintChar(buffer, uint2(cell.x + digits - 1u - i, cell.y), kShaderPrintCharZero + remaining % 10u, color);
        remaining /= 10u;
    }
    return uint2(cell.x + digits, cell.y);
}

/// Prints `value` in decimal, with a leading `-` when negative. Returns the cell after the last digit.
uint2 shaderPrintInt(RWStructuredBuffer<uint> buffer, uint2 cell, int value, float4 color)
{
    if (value < 0)
    {
        cell = shaderPrintChar(buffer, cell, kShaderPrintCharMinus, color);
        // `-(value + 1) + 1` stays in range for the most negative int.
        return shaderPrintUint(buffer, cell, uint(-(value + 1)) + 1u, color);
    }
    return shaderPrintUint(buffer, cell, uint(value), color);
}

/// Prints `value` with three decimals (`NAN`, `INF` and `-INF` for the special values; magnitudes from 2^22 print
/// as integers). Returns the cell after the last character.
uint2 shaderPrintFloat(RWStructuredBuffer<uint> buffer, uint2 cell, float value, float4 color)
{
    if (isnan(value))
    {
        cell = shaderPrintChar(buffer, cell, kShaderPrintCharN, color);
        cell = shaderPrintChar(buffer, cell, kShaderPrintCharA, color);
        return shaderPrintChar(buffer, cell, kShaderPrintCharN, color);
    }
    if (value < 0.0f)
    {
        cell = shaderPrintChar(buffer, cell, kShaderPrintCharMinus, color);
    }
    const float magnitude = abs(value);
    if (isinf(magnitude))
    {
        cell = shaderPrintChar(buffer, cell, kShaderPrintCharI, color);
        cell = shaderPrintChar(buffer, cell, kShaderPrintCharN, color);
        return shaderPrintChar(buffer, cell, kShaderPrintCharF, color);
    }
    if (magnitude >= 4194304.0f)
    {
        return shaderPrintUint(buffer, cell, uint(min(magnitude, 4294967040.0f)), color);
    }
    // Rounding in thousandths first carries into the integer part (0.9996 prints 1.000).
    const uint thousandths = uint(magnitude * 1000.0f + 0.5f);
    cell = shaderPrintUint(buffer, cell, thousandths / 1000u, color);
    cell = shaderPrintChar(buffer, cell, kShaderPrintCharDot, color);
    const uint fraction = thousandths % 1000u;
    cell = shaderPrintChar(buffer, cell, kShaderPrintCharZero + fraction / 100u, color);
    cell = shaderPrintChar(buffer, cell, kShaderPrintCharZero + (fraction / 10u) % 10u, color);
    return shaderPrintChar(buffer, cell, kShaderPrintCharZero + fraction % 10u, color);
}
