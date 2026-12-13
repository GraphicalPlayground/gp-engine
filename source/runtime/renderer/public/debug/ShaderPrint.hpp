// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "debug/ShaderPrintFont.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"

// Shader print: any shader appends world-space lines and screen-space text to one buffer (`ShaderPrint.hlsli`); after
// tonemapping, two compute passes rasterize them into an overlay that is composited over the frame. Buffer layout
// (`ShaderPrint.hlsli` mirrors every value), in 32-bit words:
//   [0]                      lineWriteTotal    Lines sent this frame (may exceed the capacity).
//   [1]                      glyphWriteTotal   Characters sent this frame (may exceed the capacity).
//   [2..3]                   reserved
//   [4 + 8 * i .. +7]        line i            `{ a.xyz, colorRGBA8, b.xyz, 0 }`, world space.
//   [kGlyphsWord + 2 * i]    glyph i           `{ cellX | cellY << 12 | character << 24, colorRGBA8 }`.
// Text is placed on a grid of `kShaderPrintCellSize`-pixel character cells, like a terminal.

namespace gp::renderer
{

/// @brief Words before the first line.
inline constexpr gp::UInt32 kShaderPrintHeaderWords = 4u;

/// @brief Header word counting the lines sent.
inline constexpr gp::UInt32 kShaderPrintLineCountWord = 0u;

/// @brief Header word counting the characters sent.
inline constexpr gp::UInt32 kShaderPrintGlyphCountWord = 1u;

/// @brief Words per line.
inline constexpr gp::UInt32 kShaderPrintLineWords = 8u;

/// @brief Words per character.
inline constexpr gp::UInt32 kShaderPrintGlyphWords = 2u;

/// @brief Lines one frame can hold.
inline constexpr gp::UInt32 kShaderPrintMaxLines = 4096u;

/// @brief Characters one frame can hold.
inline constexpr gp::UInt32 kShaderPrintMaxGlyphs = 4096u;

/// @brief First word of the character records.
inline constexpr gp::UInt32 kShaderPrintGlyphsWord =
    kShaderPrintHeaderWords + kShaderPrintMaxLines * kShaderPrintLineWords;

/// @brief Words of the whole buffer.
inline constexpr gp::UInt32 kShaderPrintBufferWords =
    kShaderPrintGlyphsWord + kShaderPrintMaxGlyphs * kShaderPrintGlyphWords;

/// @brief Edge of one character cell in output pixels; the glyph sits at column 1, row 1 of its cell.
inline constexpr gp::UInt32 kShaderPrintCellSize = 8u;

/// @brief Threads per group of the line raster pass (one line each).
inline constexpr gp::UInt32 kShaderPrintLinesPerGroup = 64u;

static_assert(
    kShaderPrintGlyphColumns + 1u <= kShaderPrintCellSize && kShaderPrintGlyphRows + 1u <= kShaderPrintCellSize
);

/// @brief `$Globals` of `ShaderPrintDraw.hlsl` (all three entry points share it).
struct ShaderPrintDrawGlobals
{
    /// @brief World to clip transform the lines are projected with (column-major).
    gp::Float32 viewProjection[16]{};

    /// @brief `{ output width, output height, 1 when the output is an sRGB target, 0 }`.
    gp::UInt32 outputSize[4]{};

    /// @brief Packed font (`packShaderPrintFont`).
    gp::UInt32 font[kShaderPrintFontWords]{};
};

static_assert(sizeof(ShaderPrintDrawGlobals) == 64u + 16u + kShaderPrintFontWords * 4u, "Mirrors the HLSL $Globals.");
static_assert(sizeof(ShaderPrintDrawGlobals) % 16u == 0u, "Constant buffers are 16-byte aligned.");

/// @brief The two raster shaders of the overlay.
struct ShaderPrintShaders
{
    /// @brief `ShaderPrintDraw.hlsl:rasterLinesCS`.
    gp::rdg::RDGComputeShader lines{};

    /// @brief `ShaderPrintDraw.hlsl:rasterGlyphsCS`.
    gp::rdg::RDGComputeShader glyphs{};
};

/// @brief Fills the draw constants: view, output size and font.
/// @param[in] viewProjection World to clip transform of the view the lines belong to.
/// @param[in] width Output width in pixels.
/// @param[in] height Output height in pixels.
/// @param[in] isSRGBOutput True when the composite target encodes sRGB on write.
/// @return Constants for every `ShaderPrintDraw.hlsl` entry point.
[[nodiscard]] GP_RENDERER_API ShaderPrintDrawGlobals makeShaderPrintDrawGlobals(
    const gp::math::Matrix4x4F& viewProjection, gp::UInt32 width, gp::UInt32 height, bool isSRGBOutput
) noexcept;

/// @brief Creates this frame's print buffer and adds the pass zeroing it.
/// @param[in,out] builder Graph builder with an active graph.
/// @return Buffer for shaders to bind as `RWStructuredBuffer<uint>` (`kShaderPrintBufferWords` words).
[[nodiscard]] GP_RENDERER_API gp::rdg::RDGBufferHandle createShaderPrintBuffer(gp::rdg::RDGBuilder& builder) noexcept;

/// @brief Rasterizes the frame's lines, then its characters, into a new overlay texture.
/// @details The overlay is RGBA8 at the output size, transparent (alpha 0) where nothing was drawn. Characters are
///          drawn after lines, on an opaque black cell, so text stays readable over geometry.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] shaders Raster shaders.
/// @param[in] printBuffer Buffer from `createShaderPrintBuffer()`.
/// @param[in] globals Constants from `makeShaderPrintDrawGlobals()`.
/// @return Overlay texture (`ShaderResource`), or invalid when `printBuffer` is.
[[nodiscard]] GP_RENDERER_API gp::rdg::RDGTextureHandle addShaderPrintOverlayPasses(
    gp::rdg::RDGBuilder& builder,
    const ShaderPrintShaders& shaders,
    gp::rdg::RDGBufferHandle printBuffer,
    const ShaderPrintDrawGlobals& globals
) noexcept;

}   // namespace gp::renderer
