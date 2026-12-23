// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "maths/vector/Vector3.hpp"
#include "postprocess/CachedTexture.hpp"
#include "Renderer.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Entries per axis of the color LUT.
/// @note Mirrors `GP_COLOR_LUT_SIZE` in `ColorLutCommon.hlsli`.
inline constexpr gp::UInt32 kColorLutSize = 32u;

/// @brief Everything the color LUT depends on. The defaults leave the picture alone.
struct ColorGrading
{
    gp::Float32 temperature{ 6500.0f };   ///< Color temperature in kelvins that shows as white.
    gp::Float32 tint{ 0.0f };             ///< `[-1, 1]`: green to magenta.
    gp::Float32 saturation{ 1.0f };       ///< 0 is gray.
    gp::Float32 contrast{ 1.0f };         ///< Around middle gray.
    gp::Float32 gain{ 1.0f };             ///< Multiplier before the tone curve.
    gp::Float32 gamma{ 1.0f };            ///< Above 1 lifts the midtones after the tone curve.
    gp::Float32 peakWhites{ 1.0f };       ///< Peak of the display as a multiple of paper white; 1 in standard range.
    bool useNeutralToneCurve{ false };    ///< Colors stay as lit up to 80% of white, instead of the filmic curve.
};

/// @brief Gain per cone response that makes light of the given color temperature show as white.
/// @param[in] temperature Color temperature in kelvins, clamped to `[1667, 25000]`.
/// @param[in] tint `[-1, 1]`: green to magenta.
/// @return Gains; exactly 1 at 6500 K and tint 0.
[[nodiscard]] GP_RENDERER_API math::Vector3<gp::Float32>
    computeWhiteBalance(gp::Float32 temperature, gp::Float32 tint) noexcept;

/// @brief Imports the color LUT and, when `grading` changed since the last bake, adds the pass that bakes it.
/// @note Call it only when the shader resolves: the cache takes the LUT as baked once its pass is added.
/// @param[in,out] builder The frame's graph builder.
/// @param[in,out] lut Persistent texture.
/// @param[in] grading Grading and display peak.
/// @param[in] shader `CombineLuts.hlsl` `mainCS`.
/// @return `Texture3D<float4>` for `Tonemap.hlsl`, or an invalid handle when it cannot be created.
[[nodiscard]] GP_RENDERER_API gp::rdg::RDGTextureHandle addCombineLutsPass(
    gp::rdg::RDGBuilder& builder,
    CachedTexture& lut,
    const ColorGrading& grading,
    const gp::rdg::RDGComputeShader& shader
) noexcept;

}   // namespace gp::renderer
