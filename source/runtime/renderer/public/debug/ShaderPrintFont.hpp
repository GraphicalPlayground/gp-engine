// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "Renderer.hpp"

// The 5x7 bitmap font of shader print. The table lives once, here: the glyph shader receives it as constants
// (`packShaderPrintFont`), so a test can check drawn pixels against the same bits.

namespace gp::renderer
{

/// @brief First character of the font (space).
inline constexpr gp::UInt32 kShaderPrintFirstCharacter = 32u;

/// @brief Characters in the font: ASCII 32 (space) to 95 (underscore). Lowercase letters print as uppercase.
inline constexpr gp::UInt32 kShaderPrintCharacterCount = 64u;

/// @brief Pixel columns of one glyph.
inline constexpr gp::UInt32 kShaderPrintGlyphColumns = 5u;

/// @brief Pixel rows of one glyph.
inline constexpr gp::UInt32 kShaderPrintGlyphRows = 7u;

/// @brief 32-bit words holding the packed font (one byte per glyph column).
inline constexpr gp::UInt32 kShaderPrintFontWords = kShaderPrintCharacterCount * kShaderPrintGlyphColumns / 4u;

/// @brief Returns the glyph that draws `character`.
/// @details Lowercase letters map to their uppercase glyph; any other character outside the font maps to `?`.
/// @param[in] character ASCII code.
/// @return Glyph index in `[0, kShaderPrintCharacterCount)`.
[[nodiscard]] GP_RENDERER_API gp::UInt32 getShaderPrintGlyphIndex(gp::UInt32 character) noexcept;

/// @brief Returns one pixel column of the glyph drawing `character`.
/// @param[in] character ASCII code.
/// @param[in] column Column, left to right; must be below `kShaderPrintGlyphColumns`.
/// @return Column bits: bit `r` is row `r` from the top (rows `0..6`); `0` for an out-of-range column.
[[nodiscard]] GP_RENDERER_API gp::UInt8 getShaderPrintGlyphColumn(gp::UInt32 character, gp::UInt32 column) noexcept;

/// @brief Packs the font for the glyph shader: byte `g * 5 + c` (glyph `g`, column `c`) goes to word `index / 4`, bits
///        `8 * (index % 4)`.
/// @param[out] outWords Receives `kShaderPrintFontWords` words.
GP_RENDERER_API void packShaderPrintFont(gp::UInt32 (&outWords)[kShaderPrintFontWords]) noexcept;

}   // namespace gp::renderer
