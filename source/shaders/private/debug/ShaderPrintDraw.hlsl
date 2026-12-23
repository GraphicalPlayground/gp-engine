// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Draws the shader print buffer (`ShaderPrint.hlsli`) over the final image.
//
// Entry points:
//   - `rasterLinesCS`  : one thread per line; projects it, clips it at the near plane and walks its pixels (DDA).
//   - `rasterGlyphsCS` : one 8x8 group per character; draws the 5x7 glyph on an opaque black cell.
//   - `compositePS`    : drawn with `Tonemap.hlsl:mainVS`; copies the overlay's drawn pixels onto the output.
// The overlay is RGBA8, alpha 0 where nothing was drawn.

#include "/Engine/Shaders/private/debug/ShaderPrint.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

// $Globals: mirrors `ShaderPrintDrawGlobals`.
float4x4 uViewProj;    // World to clip.
uint4 uOutputSize;     // x: width, y: height, z: 1 when the output target is sRGB.
uint4 uFont[20];       // Packed 5x7 font, ASCII 32..95 (`ShaderPrintFont.hpp`).

[[vk::binding(1)]] StructuredBuffer<uint> gShaderPrint;
[[vk::binding(2)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> gShaderPrintOverlay;
[[vk::binding(3)]] Texture2D<float4> gShaderPrintOverlayTexture;

static const uint kFirstCharacter = 32u;
static const uint kCharacterCount = 64u;
static const uint kGlyphColumns = 5u;
static const uint kGlyphRows = 7u;
static const uint kQuestionMark = 63u;
static const uint kMaxLineSteps = 8192u;   // Bounds one thread's work; longer lines are drawn sparsely.
static const float kNearW = 1.0e-4f;

/// Glyph of `character`: lowercase prints as uppercase, anything else outside the font as `?` (mirrors
/// `getShaderPrintGlyphIndex`).
uint getGlyphIndex(uint character)
{
    const uint folded = (character >= 97u && character <= 122u) ? character - 32u : character;
    const bool isInFont = folded >= kFirstCharacter && folded < kFirstCharacter + kCharacterCount;
    return (isInFont ? folded : kQuestionMark) - kFirstCharacter;
}

/// Whether pixel (`column`, `row`) of the glyph of `character` is lit.
bool isGlyphPixelSet(uint character, uint column, uint row)
{
    const uint byteIndex = getGlyphIndex(character) * kGlyphColumns + column;
    const uint word = uFont[byteIndex / 16u][(byteIndex / 4u) % 4u];
    const uint columnBits = (word >> (8u * (byteIndex % 4u))) & 0xFFu;
    return ((columnBits >> row) & 1u) != 0u;
}

/// Clip-space position to output pixel coordinates.
float2 clipToPixel(float4 clip)
{
    const float2 ndc = clip.xy / clip.w;
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f) * float2(uOutputSize.xy);
}

[numthreads(64, 1, 1)]
void rasterLinesCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint lineIndex = dispatchId.x;
    if (lineIndex >= min(gShaderPrint[kShaderPrintLineCountWord], kShaderPrintMaxLines))
    {
        return;
    }
    const uint base = kShaderPrintHeaderWords + lineIndex * kShaderPrintLineWords;
    const float3 a = asfloat(uint3(gShaderPrint[base], gShaderPrint[base + 1u], gShaderPrint[base + 2u]));
    const float3 b = asfloat(uint3(gShaderPrint[base + 4u], gShaderPrint[base + 5u], gShaderPrint[base + 6u]));
    const float4 color = shaderPrintUnpackColor(gShaderPrint[base + 3u]);

    float4 clipA = mul(uViewProj, float4(a, 1.0f));
    float4 clipB = mul(uViewProj, float4(b, 1.0f));
    if (clipA.w <= kNearW && clipB.w <= kNearW)
    {
        return;
    }
    // Clip the part behind the camera so the projection never divides by a negative or zero w.
    if (clipA.w <= kNearW)
    {
        clipA = lerp(clipA, clipB, (kNearW - clipA.w) / (clipB.w - clipA.w));
    }
    else if (clipB.w <= kNearW)
    {
        clipB = lerp(clipB, clipA, (kNearW - clipB.w) / (clipA.w - clipB.w));
    }

    const float2 pixelA = clipToPixel(clipA);
    const float2 delta = clipToPixel(clipB) - pixelA;
    const uint steps = uint(min(max(abs(delta.x), abs(delta.y)), float(kMaxLineSteps)));
    const float2 increment = (steps > 0u) ? delta / float(steps) : float2(0.0f, 0.0f);
    for (uint step = 0u; step <= steps; ++step)
    {
        const float2 pixel = floor(pixelA + increment * float(step));
        if (all(pixel >= 0.0f) && all(pixel < float2(uOutputSize.xy)))
        {
            gShaderPrintOverlay[uint2(pixel)] = color;
        }
    }
}

[numthreads(8, 8, 1)]
void rasterGlyphsCS(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID)
{
    const uint glyphIndex = groupId.x;
    if (glyphIndex >= min(gShaderPrint[kShaderPrintGlyphCountWord], kShaderPrintMaxGlyphs))
    {
        return;
    }
    const uint base = kShaderPrintGlyphsWord + glyphIndex * kShaderPrintGlyphWords;
    const uint packedCell = gShaderPrint[base];
    const uint2 cell = uint2(packedCell & 0xFFFu, (packedCell >> 12u) & 0xFFFu);
    const uint2 pixel = cell * kShaderPrintCellSize + threadId.xy;
    if (any(pixel >= uOutputSize.xy))
    {
        return;
    }

    // The glyph sits at column 1, row 1 of its cell; the border stays background.
    const bool isInGlyph = threadId.x >= 1u && threadId.x <= kGlyphColumns && threadId.y >= 1u &&
                           threadId.y <= kGlyphRows;
    const bool isLit = isInGlyph && isGlyphPixelSet(packedCell >> 24u, threadId.x - 1u, threadId.y - 1u);
    gShaderPrintOverlay[pixel] =
        isLit ? shaderPrintUnpackColor(gShaderPrint[base + 1u]) : float4(0.0f, 0.0f, 0.0f, 1.0f);
}

float4 compositePS(float4 position : SV_Position) : SV_Target0
{
    const float4 overlay = gShaderPrintOverlayTexture.Load(int3(int2(position.xy), 0));
    if (overlay.a <= 0.0f)
    {
        discard;
    }
    // An sRGB target encodes on write: hand it the linear value of the display color.
    const float3 rgb = (uOutputSize.z != 0u) ? decodeSRGB(overlay.rgb) : overlay.rgb;
    return float4(rgb, 1.0f);
}
